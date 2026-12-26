
#include <cstdio>
#include <cstring>
#include <cstdlib>
#define FORCE_INLINE inline
#define CPU_RAM(X) mainCPU.RAM[X]
#define DebugAssert(x)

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

FORCE_INLINE void writeAddr(unsigned int a, unsigned int v){ mainCPU.write(a,(unsigned char)v); }
FORCE_INLINE void writeZero(unsigned int a, unsigned int v){ CPU_RAM(a)=(unsigned char)v; }
FORCE_INLINE void ORA(unsigned int data) {
	mainCPU.A = mainCPU.A | data;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void AND(unsigned int data) {
	mainCPU.A = mainCPU.A & data;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void EOR(unsigned int data) {
	mainCPU.A = mainCPU.A ^ data;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void ADC(unsigned int data) {
	unsigned int result = mainCPU.A + data + mainCPU.carryResult;
	mainCPU.P =
		(mainCPU.P & (ST_INT | ST_BRK | ST_BCD | ST_UNUSED)) |					// keep flags
		(((mainCPU.A^result)&(data^result) & 0x80) >> (7 - ST_OVR_BIT));		// overflow (http://www.righto.com/2012/12/the-6502-overflow-flag-explained.html)
	mainCPU.A = result & 0xFF;
	mainCPU.carryResult = result >> 8;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void SBC(unsigned int data) {
	// TODO : possibly move overflow calculation to flag resolve?
	unsigned int result = mainCPU.A - data - 1 + mainCPU.carryResult;
	mainCPU.P =
		(mainCPU.P & (ST_INT | ST_BRK | ST_BCD | ST_UNUSED)) |					// keep flags
		(((mainCPU.A^result)&((~(data)) ^ result) & 0x80) >> (7 - ST_OVR_BIT));	// overflow (http://www.righto.com/2012/12/the-6502-overflow-flag-explained.html)
	mainCPU.A = result & 0xFF;
	mainCPU.carryResult = (~result & 0x100) >> 8;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void CMP(unsigned int data) {
	mainCPU.carryResult = (data <= mainCPU.A) ? 1 : 0;
	mainCPU.zeroResult = (mainCPU.A - data);
	mainCPU.negativeResult = mainCPU.zeroResult;
}
FORCE_INLINE void CPX(unsigned int data) {
	mainCPU.carryResult = (data <= mainCPU.X) ? 1 : 0;
	mainCPU.zeroResult = (mainCPU.X - data);
	mainCPU.negativeResult = mainCPU.zeroResult;
}
FORCE_INLINE void CPY(unsigned int data) {
	mainCPU.carryResult = (data <= mainCPU.Y) ? 1 : 0;
	mainCPU.zeroResult = (mainCPU.Y - data);
	mainCPU.negativeResult = mainCPU.zeroResult;
}
FORCE_INLINE void ASL() {
	mainCPU.carryResult = mainCPU.A >> 7;
	mainCPU.A = (mainCPU.A << 1) & 0xFF;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void LSR() {
	mainCPU.carryResult = (mainCPU.A & 0x01);
	mainCPU.A >>= 1;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = 0;
}
FORCE_INLINE void ROL() {
	mainCPU.A = (mainCPU.A << 1) | mainCPU.carryResult;
	mainCPU.carryResult = mainCPU.A >> 8;
	mainCPU.zeroResult = mainCPU.A & 0xFF;
	mainCPU.A = mainCPU.zeroResult;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void ROR() {
	unsigned int result = (mainCPU.A >> 1) | (mainCPU.carryResult << 7);
	mainCPU.carryResult = mainCPU.A & 0x01;

	mainCPU.A = result;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void SLO_MEM(unsigned int address) {
	unsigned int data = mainCPU.readNonIO(address);
	mainCPU.carryResult = data >> 7;
	data = (data << 1) & 0xFF;
	writeAddr(address, data);
	ORA(data);
}
FORCE_INLINE void RLA_MEM(unsigned int address) {
	unsigned int data = mainCPU.readNonIO(address);
	unsigned int result = (data << 1) | mainCPU.carryResult;
	mainCPU.carryResult = result >> 8;
	data = result & 0xFF;
	writeAddr(address, data);
	AND(data);
}
FORCE_INLINE void SRE_MEM(unsigned int address) {
	unsigned int data = mainCPU.readNonIO(address);
	mainCPU.carryResult = data & 0x01;
	data >>= 1;
	writeAddr(address, data);
	EOR(data);
}
FORCE_INLINE void RRA_MEM(unsigned int address) {
	unsigned int data = mainCPU.readNonIO(address);
	unsigned int result = (data >> 1) | (mainCPU.carryResult << 7);
	mainCPU.carryResult = data & 0x01;
	data = result & 0xFF;
	writeAddr(address, data);
	ADC(data);
}
FORCE_INLINE void DCP_MEM(unsigned int address) {
	unsigned int data = (mainCPU.readNonIO(address) - 1) & 0xFF;
	writeAddr(address, data);
	CMP(data);
}
FORCE_INLINE void ISC_MEM(unsigned int address) {
	unsigned int data = (mainCPU.readNonIO(address) + 1) & 0xFF;
	writeAddr(address, data);
	SBC(data);
}
FORCE_INLINE void SLO_ZERO(unsigned int address) { SLO_MEM(address); }
FORCE_INLINE void RLA_ZERO(unsigned int address) { RLA_MEM(address); }
FORCE_INLINE void SRE_ZERO(unsigned int address) { SRE_MEM(address); }
FORCE_INLINE void RRA_ZERO(unsigned int address) { RRA_MEM(address); }
FORCE_INLINE void DCP_ZERO(unsigned int address) { DCP_MEM(address); }
FORCE_INLINE void ISC_ZERO(unsigned int address) { ISC_MEM(address); }
FORCE_INLINE void SAX_MEM(unsigned int address) {
	writeAddr(address, mainCPU.A & mainCPU.X);
}
FORCE_INLINE void SAX_ZERO(unsigned int address) {
	writeZero(address, mainCPU.A & mainCPU.X);
}
FORCE_INLINE void LAX_MEM(unsigned int address) {
	unsigned int data = mainCPU.read(address);
	mainCPU.A = data;
	mainCPU.X = data;
	mainCPU.zeroResult = data;
	mainCPU.negativeResult = data;
}
FORCE_INLINE void LAX_ZERO(unsigned int address) {
	unsigned int data = CPU_RAM(address);
	mainCPU.A = data;
	mainCPU.X = data;
	mainCPU.zeroResult = data;
	mainCPU.negativeResult = data;
}
FORCE_INLINE void SHA_MEM(unsigned int address) {
	unsigned int high = ((address >> 8) + 1) & 0xFF;
	writeAddr(address, mainCPU.A & mainCPU.X & high);
}
FORCE_INLINE void SHX_MEM(unsigned int address) {
	unsigned int high = ((address >> 8) + 1) & 0xFF;
	writeAddr(address, mainCPU.X & high);
}
FORCE_INLINE void SHY_MEM(unsigned int address) {
	unsigned int high = ((address >> 8) + 1) & 0xFF;
	writeAddr(address, mainCPU.Y & high);
}
FORCE_INLINE void SHS_MEM(unsigned int address) {
	mainCPU.SP = mainCPU.A & mainCPU.X;
	unsigned int high = ((address >> 8) + 1) & 0xFF;
	writeAddr(address, mainCPU.SP & high);
}
FORCE_INLINE void LAE_MEM(unsigned int address) {
	unsigned int data = mainCPU.read(address) & mainCPU.SP;
	mainCPU.A = data;
	mainCPU.X = data;
	mainCPU.SP = data;
	mainCPU.zeroResult = data;
	mainCPU.negativeResult = data;
}
FORCE_INLINE void ANC(unsigned int data) {
	mainCPU.A = mainCPU.A & data;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
	mainCPU.carryResult = mainCPU.A >> 7;
}
FORCE_INLINE void ASR(unsigned int data) {
	mainCPU.A = mainCPU.A & data;
	mainCPU.carryResult = mainCPU.A & 0x01;
	mainCPU.A >>= 1;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void ARR(unsigned int data) {
	unsigned int value = mainCPU.A & data;
	unsigned int result = (value >> 1) | (mainCPU.carryResult << 7);
	mainCPU.carryResult = (result >> 6) & 0x01;
	mainCPU.P = (mainCPU.P & ~ST_OVR) | ((((value >> 6) ^ (value >> 5)) & 0x01) << ST_OVR_BIT);
	mainCPU.A = result & 0xFF;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void ANE(unsigned int data) {
	mainCPU.A = (mainCPU.A | 0xEE) & mainCPU.X & data;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void LXA(unsigned int data) {
	mainCPU.A = (mainCPU.A | 0xEE) & data;
	mainCPU.X = mainCPU.A;
	mainCPU.zeroResult = mainCPU.A;
	mainCPU.negativeResult = mainCPU.A;
}
FORCE_INLINE void AXS(unsigned int data) {
	unsigned int value = (mainCPU.A & mainCPU.X) - data;
	mainCPU.carryResult = (value & 0x100) ? 0 : 1;
	mainCPU.X = value & 0xFF;
	mainCPU.zeroResult = mainCPU.X;
	mainCPU.negativeResult = mainCPU.X;
}
FORCE_INLINE void NOP_OP(unsigned int data) {}
FORCE_INLINE void NOP_MEM(unsigned int address) {}
FORCE_INLINE void NOP_ZERO(unsigned int address) {}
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
