#pragma once
#include "Tracker.h"

enum class Method { Assist, Iris, Scan };
enum class Stage { Preview, Learn, Check, Ready, Typing, Result, Retry };

static float median(std::vector<float> v) {
    std::sort(v.begin(),v.end());
    return v[v.size()/2];
}
static Vec middle(const std::vector<Vec>& points) {
    std::vector<float> xs,ys;
    for(auto p:points) { xs.push_back(p.x); ys.push_back(p.y); }
    return {median(xs),median(ys)};
}

struct Session {
    Method method=Method::Assist;
    Stage stage=Stage::Preview;
    std::string pin;
    std::wstring tip, score;
    int target=0, index=0, hits=0, focus=0, blocked=0, scanDigit=1;
    double progress=0, dwell=1.05, sensitivity=1, last=0, since=0, waitUntil=0;
    double away=0, shut=0, scanTime=0, openTime=0, missing=0, pause=0;
    bool closed=false, success=false, filtered=false;
    Vec baseline, cursor, anchor[10]={};
    float eyeOpen=.27f, span=100;
    std::vector<Vec> samples;
    std::vector<float> gaps, spans;

    void resetMotion() {
        focus=blocked=0;
        scanDigit=1;
        progress=away=shut=scanTime=openTime=pause=missing=0;
        filtered=closed=false;
    }
    void select(Method next) {
        auto speed=dwell, gain=sensitivity;
        *this=Session{};
        method=next;
        dwell=speed;
        sensitivity=gain;
    }
    void begin(double now) {
        select(method);
        stage=Stage::Learn;
        target=5;
        since=now;
    }
    void startTyping(double now) {
        resetMotion();
        stage=Stage::Typing;
        pin.clear();
        waitUntil=now+.75;
        last=now;
        tip=L"";
    }
    void undo(double now) {
        if (stage!=Stage::Typing && stage!=Stage::Result) return;
        if (!pin.empty()) pin.pop_back();
        stage=Stage::Typing;
        resetMotion();
        waitUntil=now+.75;
        tip=L"已撤回一位";
    }
    void accept(int digit,double now) {
        if(stage!=Stage::Typing || digit<1 || digit>9 || pin.size()>=4) return;
        pin+=char('0'+digit);
        blocked=digit;
        progress=away=shut=0;
        waitUntil=now+.48;
        tip=L"已录入第 "+std::to_wstring(pin.size())+L" 位";
        if(pin.size()==4) {
            stage=Stage::Result;
            success=pin=="1234";
            focus=0;
        }
    }
    static bool ordered(float a,float b,float c) {
        return (b-a)*(c-b)>0 && std::abs(a-b)>.006f && std::abs(b-c)>.006f;
    }
    static float axis(float v,float a,float b,float c) {
        return (v-b)*(c-b)>=0 ? (v-b)/(c-b) : -(v-b)/(a-b);
    }
    Vec irisPoint(Vec p) const {
        return {axis(p.x,anchor[4].x,anchor[5].x,anchor[6].x),
                axis(p.y,anchor[2].y,anchor[5].y,anchor[8].y)};
    }
    static int cell(Vec p) {
        int col=p.x<-.5f?0:(p.x>.5f?2:1);
        int row=p.y<-.5f?0:(p.y>.5f?2:1);
        return row*3+col+1;
    }
    void calibrate(const Signal& s,double now) {
        const int learnOrder[]={5,4,6,2,8}, checkOrder[]={8,6,5,4,2};
        double age=now-since;
        if(s.valid && age>.55 && s.opening>.09f) {
            samples.push_back(method==Method::Iris?s.gaze:s.nose);
            gaps.push_back(s.opening);
            spans.push_back(s.span);
        }
        progress=std::min(1.,age/1.65);
        if(age<1.65) return;
        if(samples.size()<5) {
            if(age<4.5) return;
            stage=Stage::Retry;
            tip=L"有效画面不足，请正对摄像头后重试";
            target=0;
            return;
        }
        Vec p=middle(samples);
        if(stage==Stage::Learn && index==0) {
            baseline=p;
            eyeOpen=median(gaps);
            span=median(spans);
        }
        samples.clear(); gaps.clear(); spans.clear();
        since=now;
        progress=0;
        if(method!=Method::Iris) {
            stage=Stage::Ready;
            target=0;
            return;
        }
        if(stage==Stage::Learn) {
            anchor[target]=p;
            if(++index<5) {target=learnOrder[index];return;}
            bool x=ordered(anchor[4].x,anchor[5].x,anchor[6].x);
            bool y=ordered(anchor[2].y,anchor[5].y,anchor[8].y);
            if(!x || !y) {
                stage=Stage::Retry;
                tip=!x&&!y ? L"横向和纵向都难区分，可切换头部辅助" :
                    (!x ? L"左右难区分，可切换头部辅助" : L"上下难区分，可切换头部辅助");
                target=0;
                return;
            }
            stage=Stage::Check;
            index=0;
            target=checkOrder[0];
        } else {
            if(cell(irisPoint(p))==target) ++hits;
            if(++index<5) {target=checkOrder[index];return;}
            target=0;
            score=L"五点复测 "+std::to_wstring(hits)+L" / 5";
            stage=Stage::Ready;
        }
    }

    void scan(double dt,double now) {
        if(closed) {
            if(openTime>=.30) shut+=dt;
            tip=L"已暂停扫描，睁眼确认";
            return;
        }
        if(shut>=.40 && shut<=1.85) {
            accept(scanDigit,now);
            scanDigit=scanDigit%9+1;
            scanTime=openTime=0;
            return;
        }
        if(shut>1.85) openTime=0;
        shut=0;
        openTime+=dt;
        if(openTime>.30) scanTime+=dt;
        if(scanTime>=dwell*1.7) {
            scanTime=0;
            scanDigit=scanDigit%9+1;
        }
        focus=scanDigit;
        progress=scanTime/(dwell*1.7);
        tip=L"等数字亮起，闭眼约一秒后睁开";
    }
    void update(const Signal& s,double now) {
        double gap=now-last;
        double dt=std::clamp(gap,0.,.15);
        last=now;
        if(stage==Stage::Learn || stage==Stage::Check) {calibrate(s,now);return;}
        if(stage!=Stage::Ready && stage!=Stage::Typing) return;
        if(!s.valid || gap>.42) {
            missing+=dt;
            shut=openTime=0;
            focus=0;
            filtered=false;
            progress=0;
            tip=L"跟踪暂停，请回到画面中央";
            return;
        }
        missing=0;
        closed=s.opening<eyeOpen*(closed?.68f:.51f);
        if(stage==Stage::Typing && now<waitUntil) {focus=0;return;}
        if(method==Method::Scan) {
            if(stage==Stage::Typing) scan(dt,now);
            else tip=L"睁闭眼基准已记录，准备开始";
            return;
        }
        if(closed) {
            pause+=dt;
            if(pause>.24) {focus=0;progress=0;filtered=false;}
            tip=L"闭眼暂停，睁眼继续";
            return;
        }
        pause=0;
        Vec p=method==Method::Iris ? irisPoint(s.gaze) :
            (s.nose-baseline)*(1.f/(span*.21f));
        p*=float(sensitivity);
        cursor=filtered ? cursor*.55f+p*.45f : p;
        filtered=true;
        int next=cell(cursor);
        if(focus && std::abs(cursor.x-((focus-1)%3-1))<.60f &&
                    std::abs(cursor.y-((focus-1)/3-1))<.60f) next=focus;
        if(next!=focus) {focus=next;progress=0;away=0;}
        if(stage==Stage::Ready) {
            tip=method==Method::Assist ? L"轻移头部试选数字，练习时不录入" : L"看向不同数字试选，练习时不录入";
            return;
        }
        if(blocked==focus) {
            away=0;
            tip=L"已录入，请移向另一格";
            return;
        }
        if(blocked) {
            away+=dt;
            if(away<.18) return;
            blocked=0;
        }
        tip=L"保持选中，进度满后录入";
        progress+=dt/dwell;
        if(progress>=1) accept(focus,now);
    }
};
