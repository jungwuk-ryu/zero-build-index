// 자식 실행을 정지 상태로 생성 -> Job에 연결 -> 메모리 제한 설정 상태에서 재개합니다.
// 따라서 자료구조 구축 이전부터 한도가 적용됩니다. stdout은 자식 결과, stderr는 Job 결과입니다.
#define NOMINMAX
#include <windows.h>
#include <iostream>
#include <string>
#include <vector>
#include <stdexcept>

// 공백·한글·따옴표가 있는 Windows 경로를 안전한 단일 인수로 전달합니다.
static std::wstring quote(const std::wstring& arg){
 std::wstring out=L"\"";unsigned slash=0;
 for(auto ch:arg){if(ch==L'\\'){++slash;continue;}
  if(ch==L'\"'){out.append(slash*2+1,L'\\');out+=ch;}
  else {out.append(slash,L'\\');out+=ch;}slash=0;}
 out.append(slash*2,L'\\');out+=L'\"';return out;
}
int wmain(int argc,wchar_t** argv){
 HANDLE job=nullptr;PROCESS_INFORMATION pi{};
 try{
  if(argc<3)throw std::runtime_error("Usage: job_runner LIMIT_BYTES EXE ARGS...");
  auto limit=std::stoull(argv[1]);if(!limit)throw std::runtime_error("Limit must be positive");
  job=CreateJobObjectW(nullptr,nullptr);if(!job)throw std::runtime_error("CreateJobObject failed");
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
  info.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_JOB_MEMORY|JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  info.ProcessMemoryLimit=static_cast<SIZE_T>(limit);info.JobMemoryLimit=static_cast<SIZE_T>(limit);
  if(!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&info,sizeof(info)))throw std::runtime_error("SetInformationJobObject failed");
  std::wstring command;
  for(int i=2;i<argc;++i){if(i>2)command+=L' ';command+=quote(argv[i]);}
  std::vector<wchar_t> buffer(command.begin(),command.end());buffer.push_back(0);
  STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES;
  si.hStdInput=GetStdHandle(STD_INPUT_HANDLE);si.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);si.hStdError=GetStdHandle(STD_ERROR_HANDLE);
  if(!CreateProcessW(argv[2],buffer.data(),nullptr,nullptr,TRUE,CREATE_SUSPENDED,nullptr,nullptr,&si,&pi))throw std::runtime_error("CreateProcess failed");
  if(!AssignProcessToJobObject(job,pi.hProcess))throw std::runtime_error("AssignProcessToJobObject failed");
  if(ResumeThread(pi.hThread)==DWORD(-1))throw std::runtime_error("ResumeThread failed");
  if(WaitForSingleObject(pi.hProcess,INFINITE)!=WAIT_OBJECT_0)throw std::runtime_error("Wait failed");
  DWORD exit_code=1;GetExitCodeProcess(pi.hProcess,&exit_code);
  if(!QueryInformationJobObject(job,JobObjectExtendedLimitInformation,&info,sizeof(info),nullptr))throw std::runtime_error("Job memory query failed");
  std::cerr<<"{\"limit_bytes\":"<<limit<<",\"peak_job_commit_bytes\":"<<info.PeakJobMemoryUsed
           <<",\"peak_process_commit_bytes\":"<<info.PeakProcessMemoryUsed<<",\"child_exit_code\":"<<exit_code<<"}\n";
  CloseHandle(pi.hThread);CloseHandle(pi.hProcess);CloseHandle(job);return static_cast<int>(exit_code);
 }catch(const std::exception& e){
  const auto error=GetLastError();if(pi.hProcess){TerminateProcess(pi.hProcess,1);CloseHandle(pi.hProcess);}if(pi.hThread)CloseHandle(pi.hThread);if(job)CloseHandle(job);
  std::cerr<<"RUNNER ERROR: "<<e.what()<<" win32="<<error<<'\n';return 1;
 }
}
