#pragma once
// Included only by the offline test harness built with tests\interactions.cmd --stress.
#include <random>
#include <string_view>

namespace {
struct StressCounts {
    unsigned scans{}, paints{}, signals{};
};

void checkViewBounds(const Window& app) {
    CHECK(app.capacity>0);
    if(app.page!=Settings) {
        CHECK(app.offset>=0);
        CHECK(app.count() ? app.offset<app.count() : app.offset==0);
    }
    if(app.page==Connections)
        for(auto index:app.view.rows)CHECK(index<app.source.size());
    if(app.page==Processes)
        for(const auto& group:app.view.groups)CHECK(group.first<app.source.size());
    if(app.detail && app.page==Rules && app.selectedTask>=0)
        CHECK(size_t(app.selectedTask)<app.tasks.size());
}

// Deliberately interleave keyboard input, job transitions and timer updates
// before the next paint. The first job keeps the controller alive on hide.
void stressStep(Window& app,std::mt19937& random,unsigned step,unsigned action,StressCounts& counts) {
    switch(action) {
    case 0: app.show(L"C:\\Example\\Demo.exe"); break;
    case 1: restore(app,random()%2!=0); break;
    case 2:
        if(app.tasks.size()>1) {
            auto& job=app.tasks[1+random()%(app.tasks.size()-1)].job;
            signalJob(app,random()%2?job.process:job.ready);
            ++counts.signals;
        }
        break;
    case 3:
        if(app.tasks.size()<10) {
            task(app,200+step,random()%2!=0);
            app.checkJobs();
        }
        break;
    case 4:
        app.resetInput();
        app.w=870+float(random()%700);
        app.h=520+float(random()%510);
        app.scale=1+float(random()%5)/4;
        break;
    case 5: case 6: {
        fixture.rows.clear();
        const unsigned limit=random()%68;
        for(unsigned i=0;i<limit;++i)fixture.rows.push_back(sample(i));
        fixture.error=random()%10?L"":L"Test read failure";
        app.onMessage(WM_TIMER,1,0);
        break;
    }
    case 7: app.key(VK_F5); break;
    case 8: app.key(VK_ESCAPE); break;
    case 9: app.key(VK_TAB); break;
    case 10: app.key(random()%2?VK_DOWN:VK_UP); break;
    case 11: app.onMessage(WM_MOUSEWHEEL,MAKEWPARAM(0,30*(int(random()%17)-8)),0); break;
    case 12: app.key(random()%2?VK_PRIOR:VK_NEXT); break;
    default:
        if(app.detail) {
            if(action>17) {
                if(app.page==Processes && app.hasControl(ShowPid))app.choose(ShowPid);
                else app.key(VK_ESCAPE);
            }
        } else if(action==13 || action==14)app.go(Page(random()%4));
        else if(action==15 && app.page!=Settings && app.count())app.choose(Row+random()%app.capacity);
        else if(action==16 && app.page==Settings)app.choose(About);
        else if(app.page==Connections || app.page==Processes) {
            switch(action) {
            case 17: case 18: app.choose(Filter+random()%5); break;
            case 19: app.choose(Sort+random()%6); break;
            case 20: app.choose(Toggle); break;
            case 21: changeText(app.edit,random()%2?L"Demo":L""); break;
            case 22: app.setHover(Row+random()%app.capacity); break;
            case 23: app.refresh(true); break;
            }
        }
    }
    if(random()%3==0) {
        paint(app);
        checkViewBounds(app);
        ++counts.paints;
    }
}

int runInteractionStress() {
    constexpr unsigned firstSeed=1026, rounds=200, steps=5000;
    StressCounts counts;
    for(unsigned round=1;round<=rounds;++round) {
        const unsigned seed=firstSeed+round-1;
        unsigned step=0, action=0;
        try {
            {
                Window app;
                setup(app);
                app.edit=reinterpret_cast<HWND>(&app);
                task(app,6000);
                std::mt19937 random(seed);
                for(;step<steps;++step) {
                    action=random()%24;
                    stressStep(app,random,step,action,counts);
                }
                counts.scans+=fixture.scans;
            }
            // Sample only after the controller has released all event handles.
            if(round==1 || round%10==0) {
                DWORD handles{};
                CHECK(GetProcessHandleCount(GetCurrentProcess(),&handles));
                std::printf("seed=%u steps=%u scans=%u paints=%u signals=%u handles=%lu\n",
                            seed,round*steps,counts.scans,counts.paints,counts.signals,handles);
                std::fflush(stdout);
            }
        } catch(const Failure& failure) {
            std::fprintf(stderr,"FAIL seed=%u step=%u action=%u line=%d (%s)\n",
                         seed,step,action,failure.line,failure.condition);
            return 1;
        } catch(const std::exception& error) {
            std::fprintf(stderr,"FAIL seed=%u step=%u action=%u (%s)\n",seed,step,action,error.what());
            return 1;
        }
    }
    std::puts("PASS  200 deterministic offline sequences, 1000000 steps");
    return 0;
}
}
