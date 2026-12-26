#pragma once

#include "fakelua.h"
#include "jit/jit_common.h"
#include <memory>
#include <string>

namespace llvm::orc {
class LLJIT;
}// namespace llvm::orc

namespace fakelua {

class State;
struct LuaLoc;

class LlvmHandle : public JITHandle {
public:
    explicit LlvmHandle() = default;

    explicit LlvmHandle(State *s, const CompileConfig &cfg);

    ~LlvmHandle() override;

    [[nodiscard]] llvm::orc::LLJIT *GetJIT() const {
        return jit_.get();
    }

    void SetLuaLoc(LuaLoc *loc) {
        lua_loc_ = loc;
    }

    [[nodiscard]] void *LookupSymbol(const std::string &name) const;

private:
    State *s_ = nullptr;
    std::unique_ptr<llvm::orc::LLJIT> jit_;
    LuaLoc *lua_loc_ = nullptr;
};

using LlvmHandlePtr = std::shared_ptr<LlvmHandle>;

}// namespace fakelua
