#include "../src/GazeInputController.h"
#include "../src/PasswordGate.h"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

static void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Session {
    GazeInputController input;
    double now = 0.;
    std::vector<int> events;
    void frame(int cell, bool valid = true, double step = 0.05) {
        now += step;
        const int event = input.update(cell, valid, now);
        if (event) events.push_back(event);
    }
    void hold(int cell, int frames, bool valid = true, double step = 0.05) {
        for (int i = 0; i < frames; ++i) frame(cell, valid, step);
    }
};

int main() {
    { Session s; s.hold(1,15); require(s.events.empty(), "short glance must not select"); }
    { Session s; s.hold(1,120); require(s.events == std::vector<int>{1}, "long uninterrupted gaze must emit once"); }
    { Session s; s.hold(1,30); s.hold(2,3); s.hold(1,40);
      require(s.events == std::vector<int>{1}, "brief boundary crossing must not unlock"); }
    { Session s; s.hold(1,30); s.hold(0,10); s.hold(1,30);
      require(s.events == std::vector<int>({1,1}), "idle release must allow repeated digit"); }
    { Session s; s.hold(1,30); s.hold(2,40);
      require(s.events == std::vector<int>({1,2}), "new target must release then complete its own dwell"); }
    { Session s; s.hold(1,30); s.hold(0,20,false); s.hold(1,40);
      require(s.events == std::vector<int>{1}, "lost detection must not unlock a selected digit"); }
    { Session s; s.hold(1,15); s.hold(0,2,false); s.hold(1,15);
      require(s.events.empty(), "lost detection must cancel unfinished dwell"); }
    { Session s; s.hold(1,15); s.hold(2,15); require(s.events.empty(), "changing target must restart dwell"); }
    { Session s; s.hold(1,15); s.frame(1,true,2.); s.hold(1,10);
      require(s.events.empty(), "long frame gap must not count as observed gaze"); }
    { Session s; s.hold(1,30); s.frame(0,true,2.); s.hold(1,30);
      require(s.events == std::vector<int>{1}, "one distant observation must not release a lock"); }
    { Session s; s.hold(1,30); s.input.reset(); s.hold(1,30);
      require(s.events == std::vector<int>({1,1}), "explicit reset must allow a new attempt"); }
    { Session s; s.hold(1,30); s.input.update(0,true,std::numeric_limits<double>::quiet_NaN()); s.hold(1,30);
      require(s.events == std::vector<int>{1}, "invalid time must not unlock"); }
    { Session s; s.hold(1,30); s.input.update(0,true,0.1); s.hold(1,30);
      require(s.events == std::vector<int>{1}, "backward time must not unlock"); }
    { Session s; PasswordGate gate; for (int digit : {1,2,3,4}) s.hold(digit,40);
      for (int event : s.events) gate.inputDigit(static_cast<char>('0'+event));
      require(gate.entered()=="1234" && gate.state()==1, "real password gate must accept gaze sequence 1234"); }
    { Session s; PasswordGate gate; for (int i=0;i<4;++i) {s.hold(1,30); s.hold(0,10);}
      for (int event : s.events) gate.inputDigit(static_cast<char>('0'+event));
      require(gate.entered()=="1111" && gate.state()==2, "repeated digits must remain a valid input sequence"); }
    { Session fast, slow; fast.hold(3,300,true,0.02); slow.hold(3,60,true,0.1);
      require(fast.events==std::vector<int>{3} && slow.events==std::vector<int>{3}, "dwell must work at different frame rates"); }
    { Session s; s.hold(5,15); s.input.requireRelease(5); s.hold(5,50);
      require(s.events.empty(), "editing must not let a held digit refill the buffer");
      s.hold(0,10); s.hold(5,30);
      require(s.events==std::vector<int>{5}, "new deliberate selection after editing must remain possible"); }
    std::cout << "Gaze input checks passed (17 cases, including PasswordGate integration).\n";
    { PasswordGate gate; require(!gate.backspace() && gate.entered().empty() && gate.state()==0,
                               "deleting empty input must be harmless"); }
    { PasswordGate gate; for(char digit:std::string("12")) gate.inputDigit(digit);
      require(gate.backspace() && gate.entered()=="1" && gate.state()==0, "delete must remove only the last digit");
      for(char digit:std::string("234")) gate.inputDigit(digit);
      require(gate.state()==1, "partial correction must still verify correctly"); }
    { PasswordGate gate; for(char digit:std::string("1235")) gate.inputDigit(digit);
      require(gate.state()==2, "wrong password fixture must fail");
      gate.backspace(); require(gate.entered()=="123" && gate.state()==0, "deleting after failure must clear stale result");
      gate.inputDigit('4'); require(gate.state()==1, "wrong last digit must be correctable without clearing all"); }
    { PasswordGate gate; for(char digit:std::string("1234")) gate.inputDigit(digit);
      gate.backspace(); require(gate.state()==0, "editing a verified buffer must invalidate the previous result");
      gate.inputDigit('5'); require(gate.state()==2, "new contents must be verified again"); }
    { PasswordGate gate; for(char digit:std::string("12")) gate.inputDigit(digit);
      gate.backspace(); gate.backspace(); require(!gate.backspace() && gate.entered().empty() && gate.state()==0,
                                               "repeated deletion must stop safely at empty"); }
    { PasswordGate gate; for(char digit:std::string("1235")) gate.inputDigit(digit);
      gate.backspace(); gate.inputDigit('4'); gate.inputDigit('9');
      require(gate.entered()=="1234" && gate.state()==1, "editing must preserve the four digit limit"); }
    std::cout << "Password editing checks passed (6 cases).\n";
}
