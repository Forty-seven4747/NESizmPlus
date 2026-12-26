import re, sys

src = open('E:/Desktop/NESizm+/src/6502.cpp').read()

# ST_ flag constants from 6502.h
flags = '''
#define ST_CRY_BIT 0
#define ST_ZRO_BIT 1
#define ST_INT_BIT 2
#define ST_BCD_BIT 3
#define ST_BRK_BIT 4
#define ST_OVR_BIT 6
#define ST_NEG_BIT 7
#define ST_CRY (1<<ST_CRY_BIT)
#define ST_ZRO (1<<ST_ZRO_BIT)
#define ST_INT (1<<ST_INT_BIT)
#define ST_BCD (1<<ST_BCD_BIT)
#define ST_BRK (1<<ST_BRK_BIT)
#define ST_OVR (1<<ST_OVR_BIT)
#define ST_NEG (1<<ST_NEG_BIT)
#define ST_UNUSED (1<<5)
'''

# extract cpu_6502 struct-relevant fields and resolve functions from source
struct = '''
struct cpu_6502 {
    unsigned int A,X,Y,SP,P;
    unsigned int carryResult, zeroResult, negativeResult;
    unsigned char RAM[0x800];
    void resolveToP();
    void resolveFromP();
    unsigned char read(unsigned int a){ return RAM[a & 0x7FF]; }
    unsigned char readNonIO(unsigned int a){ return RAM[a & 0x7FF]; }
    void write(unsigned int a,unsigned char v){ RAM[a & 0x7FF]=v; }
};
cpu_6502 mainCPU;
'''

resolve = '''
void cpu_6502::resolveToP() {
    mainCPU.P = (mainCPU.P & (~ST_ZRO & ~ST_NEG & ~ST_CRY)) |
        ((mainCPU.zeroResult == 0) ? ST_ZRO : 0) |
        (mainCPU.carryResult) |
        (mainCPU.negativeResult & ST_NEG);
}
void cpu_6502::resolveFromP() {
    mainCPU.zeroResult = (~mainCPU.P & ST_ZRO);
    mainCPU.negativeResult = (mainCPU.P & ST_NEG);
    mainCPU.carryResult = (mainCPU.P & ST_CRY);
}
'''

# pull these function definitions verbatim from 6502.cpp
names = ['ORA','AND','EOR','ADC','SBC','CMP','CPX','CPY','ASL','LSR','ROL','ROR',
         'SLO_MEM','RLA_MEM','SRE_MEM','RRA_MEM','DCP_MEM','ISC_MEM',
         'SLO_ZERO','RLA_ZERO','SRE_ZERO','RRA_ZERO','DCP_ZERO','ISC_ZERO',
         'SAX_MEM','SAX_ZERO','LAX_MEM','LAX_ZERO','SHA_MEM','SHX_MEM','SHY_MEM','SHS_MEM','LAE_MEM',
         'ANC','ASR','ARR','ANE','LXA','AXS','NOP_OP','NOP_MEM','NOP_ZERO']

def extract(name):
    # match: FORCE_INLINE void name(...) { ... }
    pat = re.compile(r'FORCE_INLINE void ' + name + r'\([^)]*\)\s*\{')
    m = pat.search(src)
    if not m:
        raise RuntimeError('not found: '+name)
    i = m.end()-1  # at '{'
    depth=0
    for j in range(i,len(src)):
        if src[j]=='{': depth+=1
        elif src[j]=='}':
            depth-=1
            if depth==0:
                return src[m.start():j+1]
    raise RuntimeError('unbalanced: '+name)

fns = '\n'.join('FORCE_INLINE void '+'' for _ in [])  # placeholder
funcs = []
for n in names:
    txt = extract(n)
    # resolveToP calls inside CMP etc are fine
    funcs.append(txt)

harness = r'''
#include <cstdio>
#include <cstring>
#include <cstdlib>
#define FORCE_INLINE inline
#define CPU_RAM(X) mainCPU.RAM[X]
#define DebugAssert(x)
'''

stubs = '''
FORCE_INLINE void writeAddr(unsigned int a, unsigned int v){ mainCPU.write(a,(unsigned char)v); }
FORCE_INLINE void writeZero(unsigned int a, unsigned int v){ CPU_RAM(a)=(unsigned char)v; }
'''
body = flags + struct + resolve + stubs + '\n'.join(funcs)

# Test harness: set init state, run op, resolve, compare
tail = r'''
static int failures=0, total=0;
struct Vec { const char* name; unsigned char op; unsigned char imm;
  unsigned char A,X,Y,flags; unsigned char rA,rX,rY,rflags; };

void runImmediate(Vec v){
  total++;
  mainCPU.A=v.A; mainCPU.X=v.X; mainCPU.Y=v.Y;
  mainCPU.P=v.flags | ST_UNUSED; // PHP sets bit5; ACC masks B/T so init bit5 irrelevant
  mainCPU.resolveFromP();
  switch(v.op){
    case 0x0B: case 0x2B: ANC(v.imm); break;
    case 0x4B: ASR(v.imm); break;
    case 0x6B: ARR(v.imm); break;
    case 0x8B: ANE(v.imm); break;
    case 0xAB: LXA(v.imm); break;
    case 0xCB: AXS(v.imm); break;
    default: printf("unknown imm op %02X\n", v.op); failures++; return;
  }
  mainCPU.resolveToP();
  unsigned char gotFlags = mainCPU.P & (ST_CRY|ST_ZRO|ST_INT|ST_BCD|ST_OVR|ST_NEG);
  unsigned char expFlags = v.rflags & (ST_CRY|ST_ZRO|ST_INT|ST_BCD|ST_OVR|ST_NEG);
  bool ok = (mainCPU.A==v.rA)&&(mainCPU.X==v.rX)&&(mainCPU.Y==v.rY)&&(gotFlags==expFlags);
  if(!ok){
    failures++;
    printf("FAIL %s imm=%02X: A=%02X(exp %02X) X=%02X(exp %02X) Y=%02X(exp %02X) P=%02X(exp %02X)\n",
      v.name,v.imm,mainCPU.A,v.rA,mainCPU.X,v.rX,mainCPU.Y,v.rY,gotFlags,expFlags);
  }
}

// RMW memory vector: value at address, then A; expect resulting memory value + A + flags
struct RVec { const char* name; unsigned char op; unsigned char val; unsigned char A;
  unsigned char rval; unsigned char rA; unsigned char rflags; };
void runRMW(RVec v){
  total++;
  unsigned int addr=0x500;
  mainCPU.RAM[addr]=v.val; mainCPU.A=v.A;
  mainCPU.P=0; mainCPU.resolveFromP(); // initial C=0
  switch(v.op){
    case 0x07: SLO_MEM(addr); break;
    case 0x27: RLA_MEM(addr); break;
    case 0x47: SRE_MEM(addr); break;
    case 0x67: RRA_MEM(addr); break;
    case 0xC7: DCP_MEM(addr); break;
    case 0xE7: ISC_MEM(addr); break;
    default: printf("unknown rmw op %02X\n",v.op); failures++; return;
  }
  mainCPU.resolveToP();
  unsigned char gotFlags = mainCPU.P & (ST_CRY|ST_ZRO|ST_INT|ST_BCD|ST_OVR|ST_NEG);
  unsigned char expFlags = v.rflags & (ST_CRY|ST_ZRO|ST_INT|ST_BCD|ST_OVR|ST_NEG);
  bool ok=(mainCPU.RAM[addr]==v.rval)&&(mainCPU.A==v.rA)&&(gotFlags==expFlags);
  if(!ok){
    failures++;
    printf("FAIL %s val=%02X A=%02X: mem=%02X(exp %02X) A=%02X(exp %02X) P=%02X(exp %02X)\n",
      v.name,v.val,v.A,mainCPU.RAM[addr],v.rval,mainCPU.A,v.rA,gotFlags,expFlags);
  }
}

int main(){
  printf("===-host opcode verification (extracted from 6502.cpp)===\n");
  // ANC (from ACC TEST_ANC): imm, iA, iX, iY, iF -> rA,rX,rY,rF
  runImmediate({"ANC1",0x0B,0xF0,0x5A,0x64,0x45,0x04|0x02|0x01, 0x50,0x64,0x45,0x04});
  runImmediate({"ANC2",0x0B,0xF5,0x81,0x00,0x01,0x04|0x40, 0x81,0x00,0x01,0x04|0x01|0x80|0x40});
  runImmediate({"ANC3",0x0B,0x5A,0xA5,0xFF,0x5A,0x04|0x01, 0x00,0xFF,0x5A,0x04|0x02});
  // ASR
  runImmediate({"ASR1",0x4B,0xF0,0x81,0x64,0x45,0x04|0x02|0x01, 0x40,0x64,0x45,0x04});
  runImmediate({"ASR2",0x4B,0x52,0x43,0x00,0x01,0x04|0x01|0x40, 0x21,0x00,0x01,0x04|0x40});
  runImmediate({"ASR3",0x4B,0x41,0xBF,0x55,0xAA,0x04|0x02|0x01, 0x00,0x55,0xAA,0x04|0x02|0x01});
  // ARR
  runImmediate({"ARR1",0x6B,0xF2,0xEE,0x64,0x45,0x04|0x02|0x40, 0x71,0x64,0x45,0x04|0x01});
  runImmediate({"ARR2",0x6B,0x01,0x59,0x64,0x45,0x04|0x02, 0x00,0x64,0x45,0x04|0x02});
  runImmediate({"ARR3",0x6B,0x4F,0xF3,0x64,0x45,0x04|0x02|0x01, 0xA1,0x64,0x45,0x04|0x40|0x80});
  // ANE (magic-insensitive cases only)
  runImmediate({"ANE1",0x8B,0x00,0x5A,0x3B,0x45,0x04|0x02|0x01, 0x00,0x3B,0x45,0x04|0x02|0x01});
  runImmediate({"ANE2",0x8B,0xCF,0xFF,0x9F,0x99,0x04|0x02|0x40, 0x8F,0x9F,0x99,0x04|0x80|0x40});
  // LXA (magic-insensitive cases only)
  runImmediate({"LXA1",0xAB,0x00,0x5A,0x3B,0x45,0x04|0x02|0x01, 0x00,0x00,0x45,0x04|0x02|0x01});
  runImmediate({"LXA2",0xAB,0xA5,0xFF,0x8F,0x99,0x04|0x02|0x40, 0xA5,0xA5,0x99,0x04|0x80|0x40});
  // AXS
  runImmediate({"AXS1",0xCB,0x10,0xF0,0xB0,0x45,0x04|0x02|0x01, 0xF0,0xA0,0x45,0x04|0x01|0x80});
  runImmediate({"AXS2",0xCB,0x00,0x5A,0xCC,0xFF,0x04|0x02|0x01, 0x5A,0x48,0xFF,0x04|0x01});
  runImmediate({"AXS3",0xCB,0xE5,0x00,0x66,0x45,0x04|0x02|0x01|0x40, 0x00,0x1B,0x45,0x04|0x40});
  runImmediate({"AXS4",0xCB,0x45,0xC5,0x5F,0x00,0x04|0x80, 0xC5,0x00,0x00,0x04|0x02|0x01});
  runImmediate({"AXS5",0xCB,0x40,0x10,0x50,0x00,0x04|0x80, 0x10,0xD0,0x00,0x04|0x80});

  // SLO with C=0: val=0x81,A=0x00 -> ASL 0x02 C=1, ORA -> A=0x02, N=0 Z=0 C=1
  runRMW({"SLO_1",0x07,0x81,0x00, 0x02,0x02, 0x01});
  // SRE val=0x83,A=0 -> LSR 0x41 C=1, EOR -> A=0x41
  runRMW({"SRE_1",0x47,0x83,0x00, 0x41,0x41, 0x01});
  // DCP val=0x05,A=0x04 -> dec 0x04, CMP equal -> C=1 Z=1
  runRMW({"DCP_1",0xC7,0x05,0x04, 0x04,0x04, 0x01|0x02});
  // ISC val=0x05,A=0x07, C=0 -> inc 0x06, SBC: 0x07-0x06-1(?) -> depend on initial C
  // with C=0: SBC = A - data - (1-C) = 7-6-1=0 -> Z=1,C after = (0<=... ) carry=1
  runRMW({"ISC_1",0xE7,0x05,0x07, 0x06,0x00, 0x01|0x02});
  // RRA val=0x03,A=0x00,C=0 -> ROR 0x01 C=1, ADC 0+1+1=2? carry out from ROR=1 (val&1)
  runRMW({"RRA_1",0x67,0x03,0x00, 0x01,0x02, 0x00});
  // RLA val=0x41,A=0x00,C=0 -> ROL 0x82 C=0, AND 0 -> A=0 Z=1
  runRMW({"RLA_1",0x27,0x41,0x00, 0x82,0x00, 0x02});

  printf("total=%d failures=%d\n", total, failures);
  return failures?1:0;
}
'''

out = harness + body + tail
open('D:/WBwork/2026-12-19-23-12-22/research/verify_opcodes.cpp','w').write(out)
print('generated verify_opcodes.cpp, chars=', len(out))
