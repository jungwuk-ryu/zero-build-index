"""SOSD 파일을 대상으로 정답 파일 생성 → 검증 → 제한 실행 → CSV 기록.
Python 3 표준 라이브러리만 필요합니다. 실제 데이터 출처는 사용자가 기록합니다.

[ZBI 비교용 수정본] 팀 원본 run_experiment.py와 절차·통계·파일 형식이 같고, 다음 두 옵션만 추가했다.
  --bench  측정 실행 파일 (기본: build/r8_bench.exe). ZBI는 build/zbi_bench.exe (compare/zbi_r8bench.cpp)
  --runner 제한 실행기 (기본: build/job_runner.exe). Linux에서는 build/job_runner_linux
ZBI_CALL=single, ZBI_METHOD=bs0 환경 변수는 측정 실행 파일까지 그대로 전달된다.
"""
import argparse, csv, hashlib, json, pathlib, platform, random, statistics, subprocess, time

ROOT = pathlib.Path(__file__).resolve().parent
BENCH = ROOT/'build'/'r8_bench.exe'
RUNNER = ROOT/'build'/'job_runner.exe'
def sha(path):
    h=hashlib.sha256()
    with open(path,'rb') as f:
        for block in iter(lambda:f.read(8*1024*1024),b''): h.update(block)
    return h.hexdigest()
def save(path,data): path.write_text(json.dumps(data,ensure_ascii=False,indent=2),encoding='utf-8')
def execute(args):
    t=time.perf_counter()
    p=subprocess.run([str(x) for x in args],capture_output=True,text=True,encoding='utf-8',errors='replace')
    wall=(time.perf_counter()-t)*1000
    if p.returncode: raise RuntimeError(f'Exit {p.returncode}\n{p.stdout}\n{p.stderr}')
    result=json.loads(p.stdout.strip().splitlines()[-1])
    job=None
    for line in p.stderr.splitlines():
        if line.startswith('{'): job=json.loads(line)
    return result,job,wall
def warm(path):
    # 명시적 사전 읽기. OS 파일 캐시에 모든 페이지가 남아 있음을 보장하지는 않습니다.
    with open(path,'rb') as f:
        while f.read(8*1024*1024): pass
def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--data',required=True,type=pathlib.Path)
    ap.add_argument('--out',required=True,type=pathlib.Path,help='새 결과 폴더')
    ap.add_argument('--counts',type=int,nargs='+',default=[1000,1000000,10000000])
    ap.add_argument('--repeats',type=int,default=10)
    ap.add_argument('--hit-rate',type=float,default=0.5)
    ap.add_argument('--seed',type=int,default=20261105)
    ap.add_argument('--limit',type=int,default=512000000)
    ap.add_argument('--expected-rows',type=int,default=200000000)
    ap.add_argument('--source',required=True,help='공식 다운로드 URL 또는 생성기 버전·명령')
    ap.add_argument('--bench',type=pathlib.Path,default=BENCH,help='측정 실행 파일 (r8_bench.exe 또는 zbi_bench.exe)')
    ap.add_argument('--runner',type=pathlib.Path,default=RUNNER,help='제한 실행기 (job_runner.exe 또는 job_runner_linux)')
    args=ap.parse_args();data=args.data.resolve();out=args.out.resolve()
    bench=args.bench.resolve();runner=args.runner.resolve()
    if not data.is_file(): ap.error('데이터 파일이 없습니다.')
    if out.exists(): ap.error('결과 폴더가 이미 있습니다. 새 경로를 지정하세요.')
    if min(args.counts)<1 or args.repeats<1 or not 0<=args.hit_rate<=1 or args.limit<1: ap.error('Invalid numeric argument')
    if not bench.exists() or not runner.exists(): ap.error('먼저 build.ps1을 실행하세요.')
    with data.open('rb') as f: rows=int.from_bytes(f.read(8),'little')
    if rows!=args.expected_rows: ap.error(f'실제 {rows}행, 요청 {args.expected_rows}행: 다른 파일일 수 있습니다.')
    if data.stat().st_size!=8+4*rows: ap.error('uint32 SOSD 파일 길이가 아닙니다.')
    out.mkdir(parents=True)
    config=vars(args).copy();config={k:str(v) if isinstance(v,pathlib.Path) else v for k,v in config.items()}
    config.update(rows=rows,platform=platform.platform(),python=platform.python_version(),cache='explicit sequential pre-read; not cold',
                  data_sha256=sha(data),bench_sha256=sha(bench),runner_sha256=sha(runner),
                  bench_path=str(bench),runner_path=str(runner),
                  env={k:v for k,v in __import__('os').environ.items() if k.startswith('ZBI_')},
                  note='same protocol as the team R8 run_experiment.py; bench/runner selectable')
    save(out/'config.json',config)
    prefix=out/'queries';nhmax=max(int(q*args.hit_rate) for q in args.counts)
    nmmax=max(q-int(q*args.hit_rate) for q in args.counts);per=max(nhmax,nmmax)
    print('1/3 원본 기준 검색값·정답 생성',flush=True)
    generated,_,_=execute([bench,'gen',data,prefix,per,args.seed]);save(out/'generation.json',generated)
    hit=out/'queries.hit.bin';miss=out/'queries.miss.bin'
    save(out/'query_manifest.json',{'hit_sha256':sha(hit),'miss_sha256':sha(miss),'per_class':per,'seed':args.seed})
    print('2/3 별도 정답 검증 (메모리 제한 적용)',flush=True)
    verified,job,wall=execute([runner,args.limit,bench,'verify',data,hit,miss,nhmax,nmmax,'hit'])
    if verified['mismatches']!=0: raise RuntimeError('정답 불일치')
    save(out/'verification.json',{'result':verified,'job':job,'wall_ms':wall,'verified_hit_count':nhmax,'verified_miss_count':nmmax})
    print('3/3 반복 측정',flush=True)
    samples=[];rng=random.Random(args.seed)
    for rep in range(args.repeats):
        counts=args.counts.copy();rng.shuffle(counts)
        for q in counts:
            nh=int(q*args.hit_rate);nm=q-nh;order='hit' if rep%2==0 else 'miss'
            warm(data) # 매 실행 동일한 사전 읽기 정책. cold 실험이라고 부르지 않습니다.
            r,j,wall=execute([runner,args.limit,bench,'bench',data,hit,miss,nh,nm,order])
            if not j or j['child_exit_code'] or j['peak_job_commit_bytes']>args.limit: raise RuntimeError('Job 검증 실패')
            row=dict(repetition=rep+1,queries=q,hit_count=nh,miss_count=nm,order=order,**r,**j,runner_wall_ms=wall)
            # 원시 결과는 실행마다 먼저 남겨 중간 실패가 이전 성공 결과를 지우지 않게 합니다.
            with (out/'samples.jsonl').open('a',encoding='utf-8') as f:f.write(json.dumps(row)+'\n')
            samples.append(row)
            print(f'  Q={q:,} 반복={rep+1}/{args.repeats} 총={r["total_ms"]:.3f}ms commit={j["peak_job_commit_bytes"]/1e6:.2f}MB',flush=True)
    with (out/'samples.csv').open('w',newline='',encoding='utf-8-sig') as f:
        w=csv.DictWriter(f,fieldnames=list(samples[0]));w.writeheader();w.writerows(samples)
    summary=[]
    for q in args.counts:
        selected=[r for r in samples if r['queries']==q]
        if len({(r['hit_checksum'],r['miss_checksum']) for r in selected})!=1: raise RuntimeError('반복 간 결과 checksum 차이')
        row={'queries':q,'repeats':len(selected)}
        for col in ['build_ms','hit_ms','miss_ms','total_ms','runner_wall_ms']:
            vals=[r[col] for r in selected];row[col+'_mean']=statistics.mean(vals);row[col+'_sd']=statistics.stdev(vals) if len(vals)>1 else 0
        row['peak_job_commit_bytes_max']=max(r['peak_job_commit_bytes'] for r in selected)
        row['peak_working_set_bytes_max']=max(r['peak_working_set_bytes'] for r in selected)
        summary.append(row)
    with (out/'summary.csv').open('w',newline='',encoding='utf-8-sig') as f:
        w=csv.DictWriter(f,fieldnames=list(summary[0]));w.writeheader();w.writerows(summary)
    save(out/'status.json',{'completed':True,'samples':len(samples),'mismatches':0})
    print('완료:',out)
if __name__=='__main__': main()
