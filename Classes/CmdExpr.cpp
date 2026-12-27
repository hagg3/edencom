//
//  CmdExpr.cpp
//  Eden -- see CmdExpr.h.
//
#include "CmdExpr.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

bool CmdExpr::testNoGuard = false;

namespace {

const char* const kBuiltins[CmdExpr::BUILTINS] = {"px", "py", "pz", "bx", "by", "bz", "dist", "health", "gold",
                                                  "time", "isnight", "weather", "raining", "rand"};

bool digit(char c) { return c >= '0' && c <= '9'; }
bool nameStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

double unit() {   // [0, 1), 53 bits
    const uint64_t r = ((uint64_t)arc4random() << 32) | arc4random();
    return (double)(r >> 11) / 9007199254740992.0;
}

int builtinByName(const std::string& n) {
    for (int i = 0; i < CmdExpr::BUILTINS; ++i) if (n == kBuiltins[i]) return i;
    return -1;
}

}  // namespace

const CmdExpr::Func CmdExpr::kFuncs[] = {{"block", F_BLOCK, 3}, {"color", F_COLOR, 3}, {"rand", F_RAND, 2}, {"min", F_MIN, 2},
                                         {"max", F_MAX, 2},     {"abs", F_ABS, 1},     {"floor", F_FLOOR, 1}, {"sqrt", F_SQRT, 1}};

struct CmdExpr::Parser {
    CmdExpr& e;
    const std::string& s;
    size_t i = 0;
    int depth = 0;
    std::string why;   // the first mistake

    explicit Parser(CmdExpr& x) : e(x), s(x.m_src) {}
    bool ok() const { return why.empty(); }
    void fail(const std::string& w) { if (ok()) why = w; }
    void emit(int op, double num = 0, const std::string& name = std::string()) { e.m_code.push_back(Ins{op, num, name}); }

    char peek() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '$')) ++i;
        return i < s.size() ? s[i] : 0;
    }
    bool take(char c) {
        if (peek() != c) return false;
        ++i;
        return true;
    }
    void unexpected() {
        const char c = peek();
        if (!c) fail("it ends too soon");
        else if (c > ' ' && c < 127) fail(std::string("unexpected ") + c);
        else fail("unexpected character");
    }

    // The operator of this precedence level at the cursor, consumed; -1 if there is none.
    int operatorAt(int level) {
        static const struct { int level; const char* text; int op; } kOps[] = {
            {0, "||", OR}, {1, "&&", AND}, {2, "<=", LE}, {2, ">=", GE}, {2, "==", EQ}, {2, "!=", NE}, {2, "<", LT},
            {2, ">", GT},  {3, "+", ADD},  {3, "-", SUB}, {4, "*", MUL}, {4, "/", DIV}, {4, "%", MOD}};
        peek();
        for (const auto& o : kOps)
            if (o.level == level && s.compare(i, std::strlen(o.text), o.text) == 0) {
                i += std::strlen(o.text);
                return o.op;
            }
        return -1;
    }
    void binary(int level) {
        enum { COMPARISON = 2, LEVELS = 5 };
        if (level == LEVELS) { unary(); return; }
        binary(level + 1);
        while (ok()) {
            const int op = operatorAt(level);
            if (op < 0) return;
            binary(level + 1);
            emit(op);
            if (level == COMPARISON) return;   // one only: a<b<c is an error
        }
    }
    void unary() {
        std::string signs;
        for (char c = peek(); c == '-' || c == '!'; c = peek()) { signs += c; ++i; }
        primary();
        while (!signs.empty()) { emit(signs.back() == '-' ? NEG : NOT); signs.pop_back(); }
    }
    bool deeper() {
        if (++depth > MAX_DEPTH) fail("nested more than 16 deep");
        return ok();
    }
    void primary() {
        const char c = peek();
        if (digit(c) || c == '.') number();
        else if (nameStart(c)) name();
        else if (take('(')) {
            if (!deeper()) return;
            binary(0);
            if (ok() && !take(')')) unexpected();
            --depth;
        } else unexpected();
    }
    void number() {
        const size_t a = i;
        int dots = 0;
        while (i < s.size() && (digit(s[i]) || s[i] == '.')) dots += s[i++] == '.';
        const std::string t = s.substr(a, i - a);
        if (dots > 1 || t == ".") fail("not a number: " + t);
        emit(NUM, std::strtod(t.c_str(), NULL));
    }
    void name() {
        const size_t a = i;
        while (i < s.size() && (nameStart(s[i]) || digit(s[i]))) ++i;
        const std::string n = lowerName(s.substr(a, i - a));
        if (n.size() > MAX_NAME) { fail("a name has at most 24 characters"); return; }
        const int b = builtinByName(n);
        if (!take('(')) {
            if (b >= 0) emit(BUILTIN, b);
            else emit(VAR, 0, n);
            return;
        }
        const Func* f = NULL;
        for (const Func& k : kFuncs) if (n == k.name) f = &k;
        if (!f) { fail("no function " + n); return; }
        if (!deeper()) return;
        int args = 0;
        if (!take(')')) {
            do { binary(0); ++args; } while (ok() && take(','));
            if (ok() && !take(')')) unexpected();
        }
        --depth;
        if (args != f->args) fail(n + " takes " + std::to_string(f->args) + (f->args == 1 ? " number" : " numbers"));
        emit(f->op);
    }
};

CmdExpr::CmdExpr(const std::string& src) : m_src(src) {
    Parser p(*this);
    p.binary(0);
    if (p.ok() && p.peek()) p.unexpected();
    if (p.ok()) return;
    m_code.clear();
    size_t cut = 40;   // enough to find it by, never half a UTF-8 character
    while (cut < src.size() && ((unsigned char)src[cut] & 0xC0) == 0x80) --cut;
    m_error = "Bad expression " + (src.size() > cut ? src.substr(0, cut) + "..." : src) + ": " + p.why;
}

double CmdExpr::eval(const Vars& vars, Scope& scope) const {
    if (!m_error.empty()) return 0;
    std::vector<double> st;
    st.reserve(16);
    auto pop = [&]() { const double v = st.back(); st.pop_back(); return v; };
    for (const Ins& in : m_code) {
        double r = 0;
        if (in.op == NUM) r = in.num;
        else if (in.op == VAR) r = vars.get(in.name);
        else if (in.op == BUILTIN) r = (int)in.num == RAND ? unit() : scope.builtin((int)in.num);
        else if (in.op == F_BLOCK || in.op == F_COLOR) {
            const double z = pop(), h = pop(), x = pop();
            r = scope.cell(in.op == F_COLOR, x, h, z);
        } else {
            const double b = pop();
            const bool one = in.op == NEG || in.op == NOT || in.op == F_ABS || in.op == F_FLOOR || in.op == F_SQRT;
            const double a = one ? 0 : pop();
            switch (in.op) {
            case NEG: r = -b; break;
            case NOT: r = b == 0; break;
            case OR: r = a != 0 || b != 0; break;
            case AND: r = a != 0 && b != 0; break;
            case LT: r = a < b; break;
            case LE: r = a <= b; break;
            case GT: r = a > b; break;
            case GE: r = a >= b; break;
            case EQ: r = a == b; break;
            case NE: r = a != b; break;
            case ADD: r = a + b; break;
            case SUB: r = a - b; break;
            case MUL: r = a * b; break;
            case DIV: r = a / b; break;
            case MOD: r = std::fmod(a, b); break;
            case F_RAND: {
                const double lo = std::floor(std::min(a, b)), hi = std::floor(std::max(a, b));
                r = std::min(hi, lo + std::floor(unit() * (hi - lo + 1)));
                break;
            }
            case F_MIN: r = std::min(a, b); break;
            case F_MAX: r = std::max(a, b); break;
            case F_ABS: r = std::fabs(b); break;
            case F_FLOOR: r = std::floor(b); break;
            case F_SQRT: r = b > 0 ? std::sqrt(b) : 0; break;
            }
        }
        if (!testNoGuard && (!std::isfinite(r) || std::fabs(r) > 1e15)) r = 0;
        st.push_back(r);
    }
    return st.back();
}

std::string CmdExpr::format(double v) {
    char b[64];
    if (v == 0) v = 0;   // no "-0"
    std::snprintf(b, sizeof(b), v == std::floor(v) ? "%.0f" : "%.4f", v);
    return b;
}

std::string CmdExpr::lowerName(const std::string& s) {
    std::string r(s);
    for (char& c : r) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return r;
}

std::string CmdExpr::nameError(const std::string& name) {
    bool good = !name.empty() && nameStart(name[0]);
    for (char c : name) good = good && (nameStart(c) || digit(c));
    if (!good) return "Not a variable name: " + name;
    if (name.size() > MAX_NAME) return "A variable name has at most 24 characters: " + name;
    if (builtinByName(lowerName(name)) >= 0) return name + " is built in: pick another variable name";
    return "";
}

double CmdExpr::Vars::get(const std::string& name) const {
    const auto it = m_v.find(name);
    return it == m_v.end() ? 0 : it->second;
}

bool CmdExpr::Vars::set(const std::string& name, double v) {
    const auto it = m_v.find(name);
    if (it != m_v.end()) { it->second = v; return true; }
    if (m_v.size() >= MAX_VARS) return false;
    m_v.emplace(name, v);
    return true;
}
