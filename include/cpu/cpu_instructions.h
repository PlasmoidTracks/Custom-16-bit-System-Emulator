#ifndef _CPU_INSTRUCTIONS_H_
#define _CPU_INSTRUCTIONS_H_

#include <stdint.h>

// need an instruction to just push and pop the status register

typedef enum CPU_INSTRUCTION_MNEMONIC {
    // Data Manipulation
    NOP,        // Does nothing                                                 [N]o [OP]eration
    MOV,        // mov dest, src            :: src -> dest                      [MOV]e
    PUSH,       // push src                 :: sp -= 2; src -> [sp]
    POP,        // pop dest                 :: [sp] -> dest; sp += 2
    PUSHSR,     // [push] [s]tatus [r]eg    :: sp -= 2; sr -> [sp] 
    POPSR,      // [pop] [s]tatus [r]eg     :: [sp] -> sr; sp += 2
    LEA,        // lea dest, [src]          :: address of src -> dest           [L]oad [E]ffective [A]ddress

    // Jumps and Calls
    JMP,        // jmp dest         :: dest -> pc                               [J]u[MP]
    JZ,         // jz dest          :: if Z == 1, dest -> pc                    [J]ump [Z]ero
    JNZ,        // jnz dest         :: if Z == 0, dest -> pc
    JFZ,        // jfz dest         :: if FZ == 1, dest -> pc
    JNFZ,       // jnfz dest        :: if FZ == 0, dest -> pc
    JL,         // jl dest          :: if L == 1, dest -> pc
    JNL,        // jnl dest         :: if L == 0, dest -> pc
    JUL,        // jul dest         :: if UL == 1, dest -> pc
    JNUL,       // jnul dest        :: if UL == 0, dest -> pc
    JFL,        // jfl dest         :: if FL == 1, dest -> pc
    JNFL,       // jnfl dest        :: if FL == 0, dest -> pc
    JDL,        // jfl dest         :: if DL == 1, dest -> pc
    JNDL,       // jnfl dest        :: if DL == 0, dest -> pc
    JLL,        // rjfl value      :: if FL == 1, pc + value -> pc
    JNLL,       // rjnfl value     :: if FL == 0, pc + value -> pc
    JAO,        // jao dest         :: if AO == 1, dest -> pc
    JNAO,       // jnao dest        :: if AO == 0, dest -> pc                   [J]ump [N]ot [A]rithmetic [O]verflow
    JMI,        // jmi dest         :: if MI == 1, dest -> pc
    JNMI,       // jnmi dest        :: if MI == 0, dest -> pc                   [J]ump [N]ot [M]asked [I]nterrupt
    JSC,        // jsc dest         :: if SC == 1, dest -> pc
    JNSC,       // jnsc dest        :: if SC == 0, dest -> pc                   [J]ump [N]ot [S]ign [C]hange
    JLSC,       // jlsc dest        :: if LSC == 1, dest -> pc
    JNLSC,      // jnlsc dest       :: if LSC == 0, dest -> pc                  [J]ump [N]ot [L]ower [S]ign [C]hange

    CALL,       // call dest        :: sp -= 2; pc -> [sp]; dest -> pc
    RET,        // ret              :: [sp] -> pc; sp += 2

    // Arithmetic Integer Operations
    ADD,        // add dest, src    :: dest = dest + src (integer)
    ADC,        // adc dest, src    :: dest = dest + src (integer) + AO
    SUB,        // sub dest, src    :: dest = dest - src (integer)
    SBC,        // sbc dest, src    :: dest = dest - src (integer) - AO
    MUL,        // mul dest, src    :: dest = dest * src (integer)
    DIV,        // div dest, src    :: dest = dest / src (integer)
    NEG,        // neg dest         :: dest = dest ~ 0x8000
    ABS,        // abs dest         :: if dest < 0, dest = ~dest + 1
    INC,        // inc dest         :: dest = dest + 1
    DEC,        // dec dest         :: dest = dest - 1

    // Arithmetic Float Operations
    ADDF,       // addf dest, src   :: dest = dest + src (float16)  [add] [f]loat
    SUBF,       // subf dest, src   :: dest = dest - src (float16)
    MULF,       // mulf dest, src   :: dest = dest * src (float16)
    DIVF,       // divf dest, src   :: dest = dest / src (float16)

    // Arithmetic BFloat Operations
    ADDD,       // addd dest, src   :: dest = dest + src (bfloat16) [add] [d]ouble
    SUBD,       // subd dest, src   :: dest = dest - src (bfloat16)
    MULD,       // muld dest, src   :: dest = dest * src (bfloat16)
    DIVD,       // divd dest, src   :: dest = dest / src (bfloat16)

    // Arithmetic Flint Operations
    ADDL,       // addf dest, src   :: dest = dest + src (fint16)   [add] [l]ong
    SUBL,       // subf dest, src   :: dest = dest - src (fint16)
    MULL,       // mulf dest, src   :: dest = dest * src (fint16)
    DIVL,       // divf dest, src   :: dest = dest / src (fint16)

    // Type Conversion Operations
    CIF,        // cif dest         :: [c]onvert [i]nteger dest -> [f]loat -> dest
    CID,        // cid dest         :: [c]onvert [i]nteger dest -> [d]ouble -> dest
    CIL,        // cil dest         :: [c]onvert [i]nteger dest -> [l]ong -> dest
    CFI,        // cfi dest         :: [c]onvert [f]loat dest -> [i]nteger -> dest
    CFD,        // cfd dest         :: [c]onvert [f]loat dest -> [d]ouble -> dest
    CFL,        // cfl dest         :: [c]onvert [f]loat dest -> [l]ong -> dest
    CDI,        // cdi dest         :: [c]onvert [d]ouble dest -> [i]nteger -> dest
    CDF,        // cdf dest         :: [c]onvert [d]ouble dest -> [f]loat -> dest
    CDL,        // cdl dest         :: [c]onvert [d]ouble dest -> [l]ong -> dest
    CLI,        // cli dest         :: [c]onvert [l]ong dest -> [i]nteger -> dest
    CLF,        // clf dest         :: [c]onvert [l]ong dest -> [f]loat -> dest
    CLD,        // cld dest         :: [c]onvert [l]ong dest -> [d]ouble -> dest
    CBI,        // cbi dest         :: [c]onvert [b]yte to [i]nteger by sign extension (0x??80 -> 0xff80)

    // Bitwise Logic
    UBS,        // ubs dest, src    :: [U]nsigned [B]it [S]hift dest by src (left if src > 0, right if src < 0)
    SBS,        // sbs dest, src    :: [S]igned [B]it [S]hift dest by src (left if src > 0, right if src < 0) (sign-bit is copied over on right shift)
    AND,        // and dest, src    :: dest = dest & src
    OR,         // or dest, src     :: dest = dest | src
    XOR,        // xor dest, src    :: dest = dest ^ src
    NOT,        // not dest         :: dest = ~dest

    // Tests
    CMP,        // cmp src, dest    :: sets Z, N, UL, FL based on (src - dest); does not modify operands
    TST,        // tst src          :: sets Z and N based on src

    // Status Bit Manipulation
    CLZ,        // clear Z bit
    SEZ,        // set Z bit
    CLFZ,       // clear FZ bit
    SEFZ,       // set FZ bit
    CLL,        // clear N/L bit
    SEL,        // set N/L bit
    CLUL,       // clear UL bit
    SEUL,       // set UL bit
    CLFL,       // clear FL bit
    SEFL,       // set FL bit
    CLDL,       // clear DL bit
    SEDL,       // set DL bit
    CLLL,       // clear LL bit
    SELL,       // set LL bit
    CLAO,       // clear AO bit
    SEAO,       // set AO bit
    CLMI,       // clear MI bit
    SEMI,       // set MI bit
    CLSC,       // clear SC bit
    SESC,       // set SC bit
    CLLSC,       // clear LSC bit
    SELSC,       // set LSC bit

    // Conditional Operations
    CMOVZ,      // cmovXX dest, src    :: if Z=1 {src -> dest}
    CMOVNZ,     // cmovXX dest, src    :: if Z=0 {src -> dest}
    CMOVFZ,     // cmovXX dest, src    :: if FZ=1 {src -> dest}
    CMOVNFZ,    // cmovXX dest, src    :: if FZ=0 {src -> dest}
    CMOVL,      // cmovXX dest, src    :: if L=1 {src -> dest}
    CMOVNL,     // cmovXX dest, src    :: if L=0 {src -> dest}
    CMOVUL,     // cmovXX dest, src    :: if UL=1 {src -> dest}
    CMOVNUL,    // cmovXX dest, src    :: if UL=0 {src -> dest}
    CMOVFL,     // cmovXX dest, src    :: if FL=1 {src -> dest}
    CMOVNFL,    // cmovXX dest, src    :: if FL=0 {src -> dest}
    CMOVDL,     // cmovXX dest, src    :: if DL=1 {src -> dest}
    CMOVNDL,    // cmovXX dest, src    :: if DL=0 {src -> dest}
    CMOVLL,     // cmovXX dest, src    :: if DL=1 {src -> dest}
    CMOVNLL,    // cmovXX dest, src    :: if DL=0 {src -> dest}
    CMOVAO,     // cmovXX dest, src    :: if AO=0 {src -> dest}
    CMOVNAO,    // cmovXX dest, src    :: if AO=1 {src -> dest}
    CMOVMI,     // cmovXX dest, src    :: if MI=0 {src -> dest}
    CMOVNMI,    // cmovXX dest, src    :: if MI=1 {src -> dest}
    CMOVSC,     // cmovXX dest, src    :: if SC=0 {src -> dest}
    CMOVNSC,    // cmovXX dest, src    :: if SC=1 {src -> dest}
    CMOVLSC,     // cmovXX dest, src    :: if SC=0 {src -> dest}
    CMOVNLSC,    // cmovXX dest, src    :: if SC=1 {src -> dest}
    
    // Other
    INT,        // int dest         :: trigger [int]errupt; mem[SEGMENT_IRQ_TABLE + dest] -> pc
    HLT,        // hlt              :: [h]a[lt]s CPU execution

    EXT = 0x7F,        // Extended instruction signal

    // From here, instructions exceed value of 0x7f

    EXTNOP = 0x80, 

    MOVB,       // movb dest, src           :: (8-bits) src -> (8-bits) dest    [MOV]e [B]yte
    PUSHB,      // pushb                    :: (8-bits) push
    POPB,       // popb                     :: (8-bits) pop

    // Relative Jumps and Calls
    RJMP,        // rjmp value      :: pc + value -> pc                         [R]elative [J]u[MP]
    RJZ,         // rjz value       :: if Z == 1, pc + value -> pc
    RJNZ,        // rjnz value      :: if Z == 0, pc + value -> pc
    RJFZ,        // rjfz value      :: if FZ == 1, pc + value -> pc
    RJNFZ,       // rjnfz value     :: if FZ == 0, pc + value -> pc
    RJL,         // rjl value       :: if L == 1, pc + value -> pc
    RJNL,        // rjnl value      :: if L == 0, pc + value -> pc
    RJUL,        // rjul value      :: if UL == 1, pc + value -> pc
    RJNUL,       // rjnul value     :: if UL == 0, pc + value -> pc
    RJFL,        // rjfl value      :: if FL == 1, pc + value -> pc
    RJNFL,       // rjnfl value     :: if FL == 0, pc + value -> pc
    RJDL,        // rjdl value      :: if DL == 1, pc + value -> pc
    RJNDL,       // rjndl value     :: if DL == 0, pc + value -> pc
    RJLL,        // rjll value      :: if FL == 1, pc + value -> pc
    RJNLL,       // rjnll value     :: if FL == 0, pc + value -> pc
    RJAO,        // rjao value      :: if AO == 1, pc + value -> pc
    RJNAO,       // rjnao value     :: if AO == 0, pc + value -> pc
    RJMI,        // rjmi value      :: if MI == 1, pc + value -> pc
    RJNMI,       // rjnmi value     :: if MI == 0, pc + value -> pc
    RJSC,        // rjsc value      :: if SC == 1, pc + value -> pc
    RJNSC,       // rjnsc value     :: if SC == 0, pc + value -> pc
    RJLSC,        // rjsc value      :: if SC == 1, pc + value -> pc
    RJNLSC,       // rjnsc value     :: if SC == 0, pc + value -> pc

    RCALL,       // rcall value     :: sp -= 2; pc -> [sp]; pc + value -> pc

    // Cache Operations
    INV,        // [inv]alidate cache :: clears or marks all cache lines as invalid
    FTC,        // [f]e[t]ches data into [c]ache

    // Self Identification and HW-Info Operations
    HWCLOCK,    // returns the currrent [h]ard[w]are [clock] count in registers r0-r4 in little endian
    HWINSTR,    // returns the currrent [h]ard[w]are [instr]uction count in registers r0-r4 in little endian
    HWSLEEP,    // puts the CPU into [h]ard[w]are [sleep], where CPU does nothing to "save energy" (reacts to interrupts)

    // Saturated Arithmetic Signed Integer Operations
    SSA,        // ssa dest, src    :: dest = clamp((dest + src), 0x8000, 0x7fff)
    SSS,        // ssb dest, src    :: dest = clamp((dest - src), 0x8000, 0x7fff)
    SSM,        // ssm dest, src    :: dest = clamp((dest * src), 0x8000, 0x7fff)

    // Saturated Arithmetic Unsigned Integer Operations
    USA,        // usa dest, src    :: dest = min((int32_t) (dest + src), 0xffff)
    USS,        // uss dest, src    :: dest = max((int32_t) (dest - src), 0x0000)
    USM,        // usm dest, src    :: dest = min((int32_t) (dest * src), 0xffff)

    EXTNOP2 = 0x100, 

    // Number of defined instructions
    INSTRUCTION_COUNT, 
} CPU_INSTRUCTION_MNEMONIC_t;


typedef struct {
    CPU_INSTRUCTION_MNEMONIC_t mnemonic;
    char instruction_string[16];
    int argument_count;
    int single_operant_writeback;           // If an entry is one, it only uses admr, else admx
    int is_jump_instruction;                // If an entry is one, it is a jump instruction
    int is_relative_jump_instruction;       // If an entry is one, it is a relative jump instruction and will treat labels differently during assembly
} CPU_INSTRUCTION_ENCODING_t;

extern const CPU_INSTRUCTION_ENCODING_t instruction_encoding[INSTRUCTION_COUNT];

#endif
