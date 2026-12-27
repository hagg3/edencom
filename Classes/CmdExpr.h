//
//  CmdExpr.h
//  Eden -- the expressions of the command-block language (docs/console.md "Expressions and variables").
//
//  Compiled once, when the script is parsed, to a postfix program; eval() runs it with no recursion and no
//  engine access of its own (the Scope interface supplies what it reads), so the selftest runs it bare.
//  Low to high: ||, &&, ONE comparison (< <= > >= == !=, 1 or 0), + -, * / %, unary - and !, then a
//  number, ( ), a name, or name(arguments). Any `$` or space between tokens is ignored.
//  A result that is not finite or is past 1e15 is 0 at every step: that is also the divide-by-zero rule.
//
#ifndef Eden_CmdExpr_h
#define Eden_CmdExpr_h

#include <string>
#include <unordered_map>
#include <vector>

class CmdExpr {
public:
    enum { MAX_DEPTH = 16, MAX_NAME = 24, MAX_VARS = 256 };
    enum Builtin { PX = 0, PY, PZ, BX, BY, BZ, DIST, HEALTH, GOLD, TIME, ISNIGHT, WEATHER, RAINING, RAND, BUILTINS };

    // What an expression can read of the game. RAND is answered here, never asked.
    struct Scope {
        virtual double builtin(int id) = 0;
        virtual double cell(bool colour, double x, double height, double z) = 0;   // block() / color()
        virtual ~Scope() {}
    };
    // One table per world, shared by every script. Names are lower case (lowerName).
    class Vars {
    public:
        double get(const std::string& name) const;        // 0 when unset
        bool set(const std::string& name, double v);      // false: a new name past MAX_VARS
        size_t count() const { return m_v.size(); }
        void clear() { m_v.clear(); }
    private:
        std::unordered_map<std::string, double> m_v;
    };

    explicit CmdExpr(const std::string& src);
    const std::string& source() const { return m_src; }
    const std::string& error() const { return m_error; }   // "" = a good expression; else what to show
    double eval(const Vars& vars, Scope& scope) const;     // 0 for a bad one

    static std::string format(double v);                   // whole numbers without decimals, others with 4
    static std::string lowerName(const std::string& s);
    static std::string nameError(const std::string& name); // why `let` can't set it; "" = it can

    static bool testNoGuard;   // --console-mutate=exprguard: results are not checked

private:
    enum Op { NUM, VAR, BUILTIN, NEG, NOT, OR, AND, LT, LE, GT, GE, EQ, NE, ADD, SUB, MUL, DIV, MOD,
              F_BLOCK, F_COLOR, F_RAND, F_MIN, F_MAX, F_ABS, F_FLOOR, F_SQRT };
    struct Ins { int op; double num; std::string name; };   // num: NUM's value, BUILTIN's id
    struct Func { const char* name; int op; int args; };
    static const Func kFuncs[];
    struct Parser;
    std::string m_src, m_error;
    std::vector<Ins> m_code;
};

#endif
