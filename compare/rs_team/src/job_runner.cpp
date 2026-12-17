#include "platform.hpp"
#include <iostream>

using namespace sosd;
static std::wstring quote(const std::wstring& s){
    std::wstring out=L"\"";size_t slash=0;
    for(wchar_t c:s){if(c==L'\\'){++slash;continue;}
        out.append(c==L'"'?slash*2+1:slash,L'\\');out+=c;slash=0;}
    out.append(slash*2,L'\\');out+=L'"';return out;
}
int wmain(int argc,wchar_t** argv){
    try{
        require(argc>=2,"job_runner.exe PROGRAM [ARGS]");
        Handle job(CreateJobObjectW(nullptr,nullptr));require(job.h!=nullptr,"create job failed");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_JOB_MEMORY|JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        limits.BasicLimitInformation.ActiveProcessLimit=1;
        limits.ProcessMemoryLimit=512000000;limits.JobMemoryLimit=512000000;
        require(SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits))!=0,"set job limits failed");
        std::wstring command;for(int i=1;i<argc;++i){if(i>1)command+=L' ';command+=quote(argv[i]);}
        STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
        si.dwFlags=STARTF_USESTDHANDLES;si.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);si.hStdError=GetStdHandle(STD_ERROR_HANDLE);
        auto start=Clock::now();
        require(CreateProcessW(nullptr,command.data(),nullptr,nullptr,TRUE,CREATE_SUSPENDED|CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)!=0,"create process failed");
        Handle process(pi.hProcess),thread(pi.hThread);
        if(!AssignProcessToJobObject(job.h,process.h)){TerminateProcess(process.h,1);throw std::runtime_error("assign job failed");}
        // Fixed logical CPU; one worker, fresh process, default scheduling priority.
        if(!SetProcessAffinityMask(process.h,DWORD_PTR(1)<<2)){TerminateProcess(process.h,1);throw std::runtime_error("set CPU affinity failed");}
        require(ResumeThread(thread.h)!=DWORD(-1),"resume failed");WaitForSingleObject(process.h,INFINITE);
        DWORD code=1;GetExitCodeProcess(process.h,&code);
        require(QueryInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits),nullptr)!=0,"query job failed");
        std::cerr<<"{\"job_limit_bytes\":512000000,\"peak_job_commit_bytes\":"<<limits.PeakJobMemoryUsed
            <<",\"peak_process_commit_bytes\":"<<limits.PeakProcessMemoryUsed<<",\"runner_wall_ms\":"<<millis(start,Clock::now())
            <<",\"cpu_affinity_mask\":4,\"exit_code\":"<<code<<"}\n";
        return int(code);
    }catch(const std::exception& e){std::cerr<<"ERROR: "<<e.what()<<'\n';return 1;}
}
