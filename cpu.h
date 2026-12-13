#pragma once
#include <stdint.h>
typedef struct {
	

	struct {
		union {
			struct {
				uint8_t f;
				uint8_t a;
			};
			uint16_t af;
		};
	};

	struct {
		union {
			struct {
				uint8_t c;
				uint8_t b;
			};
			uint16_t bc;
		};
	};

	struct {
		union {
			struct {
				uint8_t e;
				uint8_t d;
			};
			uint16_t de;
		};
	};

	struct {
		union {
			struct {
				uint8_t l;
				uint8_t h;
			};
			uint16_t hl;
		};
	};
	uint16_t sp;
	uint16_t pc;

	uint8_t ime;
	bool halted; // set by HALT, cleared when any enabled interrupt is pending

	uint8_t currentIstructionOpCode;
	uint8_t currentIstructionCBOpCode;
	uint8_t currentIstructionCycles;
	uint64_t totalCycles;

	const char* currentInstruction;

} cpu_t;

#define FLAG_ZERO 0b10000000
#define FLAG_SUBTRACT 0b01000000
#define FLAG_HALF_CARRY 0b00100000
#define FLAG_CARRY 0b00010000

typedef struct gameboy_s gameboy_t;

void cpuInit(gameboy_t* gb);
void cpuStep(gameboy_t* gb);
void HandleInterrupts(gameboy_t* gb);

uint8_t cpuCurrentIstructionCycles(gameboy_t* gb);
