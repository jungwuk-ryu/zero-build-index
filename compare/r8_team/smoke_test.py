"""소규모 합성 파일로 전체 측정 도구를 시험합니다. 공식 SOSD 결과가 아닙니다."""
import json, pathlib, random, struct, subprocess, sys, tempfile
ROOT=pathlib.Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='r8_test_', dir=ROOT/'build') as tmp:
    folder=pathlib.Path(tmp);n=100000
    rng=random.Random(42)
    for name,data in [('dense',list(range(42,42+n))),('sparse',sorted(rng.randrange(2**32-1) for _ in range(n)))]:
        path=folder/(name+'.bin');path.write_bytes(struct.pack('<Q',n)+struct.pack('<'+'I'*n,*data))
        subprocess.run([sys.executable,'-X','utf8',str(ROOT/'run_experiment.py'),'--data',str(path),'--out',str(folder/name),
                        '--expected-rows',str(n),'--counts','1000','10000','--repeats','2','--source','synthetic smoke test, NOT official SOSD'],check=True)
        assert json.loads((folder/name/'verification.json').read_text())['result']['mismatches']==0
    runner=ROOT/'build'/'job_runner.exe';bench=ROOT/'build'/'r8_bench.exe'
    for amount,success in [(67108864,True),(629145600,False)]:
        r=subprocess.run([str(runner),'512000000',str(bench),'probe',str(amount)],capture_output=True,text=True)
        assert (r.returncode==0)==success,(amount,r.stdout,r.stderr)
    # 잘못된 정답 파일을 검증기가 실제로 거절하는지 검사합니다.
    hit=folder/'dense'/'queries.hit.bin';b=bytearray(hit.read_bytes());b[12:20]=struct.pack('<q',-123);hit.write_bytes(b)
    r=subprocess.run([str(runner),'512000000',str(bench),'verify',str(folder/'dense.bin'),str(hit),
                      str(folder/'dense'/'queries.miss.bin'),'10','10','hit'],capture_output=True,text=True)
    assert r.returncode!=0 and json.loads(r.stdout)['mismatches']>0
    (ROOT/'tool_validation.json').write_text(json.dumps({
        'scope':'synthetic 100000-row fixtures only; NOT official SOSD 200M results',
        'end_to_end_dense_sparse':True,'runs_per_dataset':4,
        'oracle_corruption_rejected':True,'allocation_64MiB_allowed':True,
        'allocation_600MiB_rejected_under_512MB_job':True
    },indent=2),encoding='utf-8')
    print('PASS: two end-to-end synthetic runs; Job allocation allowed/rejected; bad oracle rejected')
