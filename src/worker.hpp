#pragma once
#include <chrono>
#include <functional>
#include <future>
#include <stdexcept>
#ifdef DEMENTRE_ORBIS
#include <orbis/libkernel.h>
#endif

namespace dementre::platform {
// One joinable operation. Never retry a task that was already started.
template<class T> class Worker {
    std::future<T> result;
#ifdef DEMENTRE_ORBIS
    OrbisPthread thread{};
    bool joinable=false;
    std::packaged_task<T()> task;
    static void* execute(void* arg){
        static_cast<Worker*>(arg)->task();
        return nullptr;
    }
#endif
public:
    Worker()=default;
    Worker(const Worker&)=delete;
    Worker& operator=(const Worker&)=delete;
    ~Worker(){wait();}
    bool valid()const{return result.valid();}
    bool ready()const{
        return valid()&&result.wait_for(std::chrono::milliseconds(0))==std::future_status::ready;
    }
    void wait(){
        if(valid())result.wait();
#ifdef DEMENTRE_ORBIS
        if(joinable){
            scePthreadJoin(thread,nullptr);
            joinable=false;
        }
#endif
    }
    T get(){wait();return result.get();}
    void start(std::function<T(bool,int)> run){
        if(valid())throw std::logic_error("Задание уже запущено");
        int error=0;
#ifdef DEMENTRE_ORBIS
        task=std::packaged_task<T()>([run]{return run(true,0);});
        auto pending=task.get_future();
        OrbisPthreadAttr attr{};
        error=scePthreadAttrInit(&attr);
        if(!error){
            // Bound stack use explicitly for parsing, TLS and diagnostic calls.
            error=scePthreadAttrSetstacksize(&attr,2*1024*1024);
            if(!error)error=scePthreadCreate(&thread,&attr,&execute,this,"DementreWorker");
            scePthreadAttrDestroy(&attr);
            if(!error){
                joinable=true;
                result=std::move(pending);
                return;
            }
        }
        task={};
#endif
        result=std::async(std::launch::async,std::move(run),false,error);
    }
};
}
