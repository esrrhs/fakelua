#pragma once

#include "compile/compile_common.h"
#include "fakelua.h"

namespace fakelua {

class State;

class LlvmJitter {
public:
    explicit LlvmJitter(State *s);

    void Compile(const ParseResult &pr, const GenResult &gr, const CompileConfig &cfg);

private:
    State *s_;
};

}// namespace fakelua
