// EyeKey 5.0 课程设计。摄像头图像与校准参数只在内存中处理。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Input.h"
#include <opencv2/highgui.hpp>
#include <opencv2/videoio.hpp>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#ifdef _WIN32
#include <windows.h>
#endif

using cv::Mat;
using cv::Rect;
using cv::Scalar;
using std::wstring;
const Scalar ink(51,35,24), muted(116,100,85), teal(110,113,0), mint(218,244,221);
const Scalar paper(247,248,245), white(255,255,255), lineColor(226,230,222);
const Scalar coral(57,72,183);
const char* title="EyeKey 5.0";
static double clockTime() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// 预渲染的中文字符表随程序一起提供，系统无须安装字体。
struct Glyph {Mat mask; int advance;};
std::map<wchar_t,Glyph> font;
static bool loadFont() {
    std::ifstream f("models/ui.bin",std::ios::binary);
    unsigned short code;
    while(f.read(reinterpret_cast<char*>(&code),2)) {
        int width=f.get();
        if(width<1 || width>40) return false;
        Mat m(44,40,CV_8U);
        if(!f.read(reinterpret_cast<char*>(m.data),1760)) return false;
        font[code]={m,width};
    }
    return !font.empty();
}
static void label(Mat& im,const wstring& text,int x,int y,int height,Scalar color,bool centered=false) {
    const double scale=height/32.;
    double width=0;
    for(wchar_t c:text) width+=font.at(c).advance*scale;
    double pos=centered ? x-width/2 : x;
    for(wchar_t c:text) {
        const auto& glyph=font.at(c);
        Mat mask;
        cv::resize(glyph.mask,mask,{},scale,scale,cv::INTER_AREA);
        int px=cvRound(pos),py=y-mask.rows/2;
        for(int j=0;j<mask.rows;++j) {
            if(py+j<0 || py+j>=im.rows) continue;
            auto* row=im.ptr<cv::Vec3b>(py+j);
            for(int i=0;i<mask.cols;++i) {
                int a=mask.at<unsigned char>(j,i);
                if(!a || px+i<0 || px+i>=im.cols) continue;
                auto& v=row[px+i];
                for(int ch=0;ch<3;++ch) v[ch]=uchar((v[ch]*(255-a)+color[ch]*a)/255);
            }
        }
        pos+=glyph.advance*scale;
    }
}
static void panel(Mat& im,Rect r,Scalar color,int radius=14) {
    int d=std::min({radius,r.width/2,r.height/2});
    cv::rectangle(im,Rect(r.x+d,r.y,r.width-2*d,r.height),color,-1);
    cv::rectangle(im,Rect(r.x,r.y+d,r.width,r.height-2*d),color,-1);
    for(int x:{r.x+d,r.x+r.width-d-1})
        for(int y:{r.y+d,r.y+r.height-d-1}) cv::circle(im,{x,y},d,color,-1,cv::LINE_AA);
}
static Rect keyBox(int n) {return {38+((n-1)%3)*237,140+((n-1)/3)*155,222,140};}
static Rect tab(int n) {return {412+153*n,22,144,46};}
static Rect action(789,510,322,54), undoButton(789,576,155,42), clearButton(956,576,155,42);
static Rect speedButton(38,616,216,45), gainButton(270,616,230,45), recalButton(516,616,218,45);
static void button(Mat& im,Rect r,const wstring& text,bool primary=false) {
    panel(im,r,primary?teal:Scalar(235,239,232),10);
    label(im,text,r.x+r.width/2,r.y+r.height/2,19,primary?white:ink,true);
}
static std::wstring primaryText(Stage stage) {
    switch(stage) {
    case Stage::Preview: return L"开始校准   空格";
    case Stage::Ready: return L"开始输入   空格";
    case Stage::Typing: return L"清空并练习  空格";
    case Stage::Result: return L"再试一次   空格";
    case Stage::Retry: return L"重新校准   空格";
    default: return L"取消校准   空格";
    }
}
static void paint(Mat& im,const Mat& frame,const Session& s,const Signal& input) {
    im.create(700,1152,CV_8UC3);
    im.setTo(paper);
    label(im,L"EyeKey",38,43,32,teal);
    label(im,L"眼控密码",165,44,22,ink);
    const wstring tabs[]={L"头部辅助  H",L"虹膜凝视  G",L"闭眼扫描  B"};
    for(int i=0;i<3;i++) button(im,tab(i),tabs[i],int(s.method)==i);
    label(im,L"退出  Esc",1000,44,17,muted);
    cv::line(im,{38,83},{1112,83},lineColor,2);
    bool learning=s.stage==Stage::Learn || s.stage==Stage::Check;
    wstring info=s.tip;
    if(learning) {
        info=s.stage==Stage::Check?L"复测   ":L"校准   ";
        info+=s.method==Method::Iris ? L"看向金色数字 "+std::to_wstring(s.target)+L"     "+std::to_wstring(s.index+1)+L" / 5" : L"请看正中间的 5，保持自然睁眼";
    }
    if(s.stage==Stage::Preview) info=s.method==Method::Assist ? L"脸对准镜头，校准后轻移头部选数字" :
        (s.method==Method::Iris ? L"头部保持稳定，依次注视五个目标" : L"数字轮流亮起，闭眼约一秒再睁开确认");
    if(!input.valid && s.stage!=Stage::Result && s.stage!=Stage::Retry) info=L"请正对摄像头，让整张脸进入画面";
    if(s.stage==Stage::Result) info=s.success?L"验证成功，密码正确":L"密码错误，按 R 重试或撤回最后一位";
    label(im,info,38,111,21,s.stage==Stage::Retry || (s.stage==Stage::Result&&!s.success)?coral:ink);
    for(int i=1;i<=9;i++) {
        Rect r=keyBox(i);
        bool hot=s.focus==i, target=s.target==i;
        panel(im,r,target?Scalar(114,207,255):hot?teal:white,18);
        label(im,std::to_wstring(i),r.x+r.width/2,r.y+64,53,hot?white:ink,true);
        if(hot || target) {
            int length=int(178*std::clamp(s.progress,0.,1.));
            cv::line(im,{r.x+22,r.y+118},{r.x+200,r.y+118},hot?Scalar(150,145,50):white,5);
            if(length) cv::line(im,{r.x+22,r.y+118},{r.x+22+length,r.y+118},hot?mint:teal,5);
        }
    }
    if(s.filtered && input.valid && !s.closed && (s.stage==Stage::Typing||s.stage==Stage::Ready)) {
        int x=386+cvRound(std::clamp(s.cursor.x,-1.35f,1.35f)*237);
        int y=365+cvRound(std::clamp(s.cursor.y,-1.3f,1.3f)*155);
        cv::circle(im,{x,y},9,ink,2,cv::LINE_AA);
        cv::circle(im,{x,y},6,{96,191,255},-1,cv::LINE_AA);
    }
    panel(im,{770,101,360,565},white,20);
    label(im,L"取景",790,131,20,ink);
    label(im,!input.valid?L"未检测到人脸":s.closed?L"闭眼":L"已跟踪",963,131,17,input.valid?teal:coral);
    Rect view(789,156,322,189);
    double ratio=std::min(double(view.width)/frame.cols,double(view.height)/frame.rows);
    Mat image;
    cv::resize(frame,image,{},ratio,ratio);
    if(input.valid) {
        for(auto p:{input.left,input.right,input.nose})
            cv::circle(image,cv::Point(cvRound(p.x*ratio),cvRound(p.y*ratio)),3,{88,255,191},-1,cv::LINE_AA);
    }
    cv::rectangle(im,view,ink,-1);
    image.copyTo(im(Rect(view.x+(view.width-image.cols)/2,view.y+(view.height-image.rows)/2,image.cols,image.rows)));
    label(im,s.stage==Stage::Ready?L"练习中，尚未录入":s.stage==Stage::Typing?L"正在输入":s.stage==Stage::Result?L"验证结果":L"四位演示密码",790,378,20,ink);
    for(int i=0;i<4;i++) {
        panel(im,{790+83*i,401,71,58},paper,10);
        if(i<int(s.pin.size())) cv::circle(im,{825+83*i,430},9,teal,-1,cv::LINE_AA);
        else cv::line(im,{813+83*i,437},{837+83*i,437},lineColor,3);
    }
    label(im,s.score.empty()?L"重新校准  C     清空  R":s.score,790,482,17,muted);
    button(im,action,primaryText(s.stage),true);
    button(im,undoButton,L"撤回  退格");
    button(im,clearButton,L"清空  R");
    label(im,L"本机处理   ·   眼控演示  5.0",950,641,16,muted,true);
    button(im,speedButton,s.dwell<1?L"速度  快":s.dwell>1.2?L"速度  慢":L"速度  标准");
    button(im,gainButton,s.sensitivity>1.1?L"灵敏度  高":s.sensitivity<.9?L"灵敏度  低":L"灵敏度  标准");
    button(im,recalButton,L"重新校准  C");
}
static int clickKey=0;
static void mouseAction(int event,int x,int y,int,void*) {
    if(event!=cv::EVENT_LBUTTONDOWN) return;
    cv::Point pos(x,y);
    for(int i=0;i<3;++i) if(tab(i).contains(pos)) clickKey="hgb"[i];
    if(action.contains(pos)) clickKey=' ';
    if(clearButton.contains(pos)) clickKey='r';
    if(undoButton.contains(pos)) clickKey=8;
    if(speedButton.contains(pos)) clickKey='t';
    if(gainButton.contains(pos)) clickKey='s';
    if(recalButton.contains(pos)) clickKey='c';
    if(Rect(985,20,135,50).contains(pos)) clickKey=27;
}
static void handle(Session& s,int key,double now) {
    if(key>='A' && key<='Z') key+='a'-'A';
    if(key=='h') s.select(Method::Assist);
    if(key=='g') s.select(Method::Iris);
    if(key=='b') s.select(Method::Scan);
    if(key=='t') s.dwell=s.dwell<1?1.05:s.dwell>1.2?.78:1.45;
    if(key=='s') s.sensitivity=s.sensitivity<.9?1:s.sensitivity>1.1?.72:1.45;
    if(key==8) s.undo(now);
    if(key=='c') s.begin(now);
    if(key=='r' && (s.stage==Stage::Typing || s.stage==Stage::Result)) s.startTyping(now);
    if(key!=' ') return;
    switch(s.stage) {
    case Stage::Learn: case Stage::Check: s.select(s.method);break;
    case Stage::Preview: case Stage::Retry: s.begin(now);break;
    case Stage::Ready: case Stage::Result: s.startTyping(now);break;
    case Stage::Typing:
        s.resetMotion();
        s.stage=Stage::Ready;
        s.pin.clear();
        break;
    }
}

#ifdef _WIN32
static void centerWindow() {
    HWND window=FindWindowW(nullptr,L"EyeKey 5.0");
    if(!window) return;
    RECT work={}, outer={}, inner={};
    if(!SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0) ||
       !GetWindowRect(window,&outer) || !GetClientRect(window,&inner)) return;
    int w=work.right-work.left,h=work.bottom-work.top;
    int dw=outer.right-outer.left-inner.right,dh=outer.bottom-outer.top-inner.bottom;
    double scale=std::min((w-dw-24)/1152.,(h-dh-24)/700.);
    scale=std::clamp(scale,.25,1.35);
    int fullW=int(1152*scale)+dw,fullH=int(700*scale)+dh;
    SetWindowPos(window,nullptr,work.left+(w-fullW)/2,work.top+(h-fullH)/2,fullW,fullH,SWP_NOZORDER);
}
#endif
#ifndef EYEKEY_TEST
int main(int argc,char** argv) {
    try {
#ifdef _WIN32
        wchar_t path[MAX_PATH]={};
        DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
        if(n>0 && n<MAX_PATH) {
            wstring dir(path,n);
            dir=dir.substr(0,dir.find_last_of(L'\\'));
            if(GetFileAttributesW((dir+L"\\models\\face.onnx").c_str())!=INVALID_FILE_ATTRIBUTES)
                SetCurrentDirectoryW(dir.c_str());
        }
#endif
        cv::setNumThreads(3);
        Tracker tracker;
        if(!loadFont() || !tracker.load()) {
            std::cerr<<"Missing models. Extract the full EyeKey folder and run from the project directory.\n";
            return 1;
        }
        cv::VideoCapture camera;
        Mat frame,canvas;
        int selected=argc>1 ? std::stoi(argv[1]) : -1;
        for(int i=0;i<3;++i) {
            int device=selected>=0?selected:i;
            if(camera.open(device)) {
                camera.set(cv::CAP_PROP_FRAME_WIDTH,640);
                camera.set(cv::CAP_PROP_FRAME_HEIGHT,480);
                for(int attempt=0;attempt<8;++attempt) {
                    if(camera.read(frame) && !frame.empty() && cv::mean(frame)[1]>4) break;
                    frame.release();
                }
                if(!frame.empty()) break;
                camera.release();
            }
            if(selected>=0) break;
        }
        if(frame.empty()) {std::cerr<<"Camera unavailable. Close other camera apps and retry.\n";return 2;}
        cv::namedWindow(title,cv::WINDOW_NORMAL);
        cv::resizeWindow(title,1152,700);
        cv::setMouseCallback(title,mouseAction);
#ifdef _WIN32
        centerWindow();
#endif
        Session session;
        while(true) {
            cv::flip(frame,frame,1);
            auto signal=tracker.read(frame);
            auto previous=session.stage;
            size_t count=session.pin.size();
            session.update(signal,clockTime());
            if(session.pin.size()>count) {
                std::cout<<"Input "<<session.pin.size()<<"/4 via "<<
                  (session.method==Method::Iris?"iris":session.method==Method::Assist?"assist":"blink")<<std::endl;
#ifdef _WIN32
                MessageBeep(MB_OK);
#endif
            }
            if(previous!=Stage::Result && session.stage==Stage::Result)
                std::cout<<(session.success?"ACCESS GRANTED":"WRONG PASSWORD")<<std::endl;
            paint(canvas,frame,session,signal);
            cv::imshow(title,canvas);
            int key=cv::waitKey(10);
            if(clickKey) {key=clickKey;clickKey=0;}
            if(key==27 || key=='q' || cv::getWindowProperty(title,cv::WND_PROP_VISIBLE)<1) break;
            if(key>=0) handle(session,key,clockTime());
            if(!camera.read(frame) || frame.empty()) {std::cerr<<"Camera disconnected.\n";return 3;}
        }
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<std::endl;
        return 4;
    }
    return 0;
}
#endif
