// 在 EyeKey 目录编译，包含 main.cpp 中的界面，不使用摄像头。
// 测试时不要定义 NDEBUG。定义 SAVE_UI 可另存 BGR 原始画布。
#ifdef NDEBUG
#undef NDEBUG
#endif
#define EYEKEY_TEST
#include "main.cpp"
#include <cassert>
int main(){
    assert(loadFont());
    Signal base;
    base.valid=true; base.nose={320,240}; base.left={270,200};
    base.right={370,200}; base.span=100; base.opening=.28f;
    Session s;
    double t=0;
    auto feed=[&](Signal a,int n){while(n--){t+=.08;s.update(a,t);}};
    auto draw=[&](const char* f){
        Mat m,frame(480,640,CV_8UC3,Scalar(42,51,54));
        cv::putText(frame,"SIMULATION",{135,367},0,1.7,{206,220,215},3);
        paint(m,frame,s,base);
#ifdef SAVE_UI
        std::ofstream(f,std::ios::binary).write((char*)m.data,m.total()*3);
#endif
    };
    auto aim=[&](int digit,int n){
        Signal a=base;
        a.nose+=Vec((digit-1)%3-1,(digit-1)/3-1)*21.f;
        feed(a,n);
    };
    s.begin(t);feed(base,25);
    for(int i=1;i<=9;i++){aim(i,18);assert(s.focus==i && s.pin.empty());}
    std::cout<<"01 PASS H practice: nine simulated positions, no entry\n";
    s.startTyping(t);aim(1,15);assert(s.pin.empty());
    std::cout<<"02 PASS short stay\n";
    aim(1,42);assert(s.pin=="1");
    std::cout<<"03 PASS sustained hold: only one entry\n";
    aim(2,32);draw("/tmp/key2.raw");aim(3,32);aim(4,32);
    assert(s.stage==Stage::Result && s.success && s.pin=="1234");draw("/tmp/key4.raw");
    std::cout<<"04 PASS H 1234 accepted\n";
    handle(s,8,t);assert(s.pin=="123");aim(5,32);
    assert(!s.success && s.stage==Stage::Result && s.pin=="1235");draw("/tmp/keyE.raw");
    std::cout<<"05 PASS undo then 1235 rejected\n";
    handle(s,'r',t);aim(4,16);feed({},24);assert(s.pin.empty() && !s.progress && !s.focus);
    std::cout<<"06 PASS reset, interrupted dwell and lost face\n";
    aim(1,32);aim(2,5);aim(1,32);assert(s.pin=="11");
    std::cout<<"07 PASS leave and return: 11\n";
    s.select(Method::Iris);s.begin(t);feed(base,110);assert(s.stage==Stage::Retry);
    std::cout<<"08 PASS G indistinguishable positions rejected\n";
    s.begin(t);
    for(int k=0;k<220 && (s.stage==Stage::Learn || s.stage==Stage::Check);k++){
        int d=s.target;Signal a=base;
        a.gaze=Vec((d-1)%3-1,(d-1)/3-1)*.05f;
        if(k==53)draw("/tmp/keyG.raw");
        feed(a,1);
    }
    assert(s.stage==Stage::Ready && s.hits==5);
    std::cout<<"09 PASS G ideal synthetic points 5/5\n";
    s.select(Method::Scan);s.begin(t);feed(base,25);s.startTyping(t);
    Signal shut=base;shut.opening=0;
    feed(base,18);feed(shut,2);feed(base,1);assert(s.pin.empty());
    std::cout<<"10 PASS B short blink ignored\n";
    s.startTyping(t); // 独立测试从数字 1 开始的新一轮扫描
    for(int k=0;k<4;k++){feed(base,18);feed(shut,10);feed(base,1);}
    assert(s.success && s.pin=="1234");
    std::cout<<"11 PASS B simulated long blinks accepted 1234\n";
}
