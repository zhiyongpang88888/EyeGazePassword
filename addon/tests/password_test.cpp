#include "../PasswordGate.h"
#include <cassert>
#include <iostream>
#include <string>

int main() {
    PasswordGate gate;
    gate.inputDigit('0');
    gate.inputDigit('x');
    assert(gate.entered().empty() && gate.state() == 0);
    for (char digit : std::string("1234")) gate.inputDigit(digit);
    assert(gate.state() == 1 && gate.entered() == "1234");
    gate.inputDigit('5');
    assert(gate.entered() == "1234");
    gate.clear();
    for (char digit : std::string("1111")) gate.inputDigit(digit);
    assert(gate.state() == 2);
    gate.clear();
    assert(gate.entered().empty() && gate.state() == 0);
    for (char digit : std::string("1234")) gate.inputDigit(digit);
    assert(gate.state() == 1);
    std::cout << "Password success, failure, reset and invalid-input tests passed\n";
}
