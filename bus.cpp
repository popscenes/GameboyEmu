#include "bus.h"
#include "cart.h"
#include "timer.h"
#include "screen.h"
#include "GameBoy.h"
#include "debug.h"
#include "apu.h"
#include <stdio.h>

// Serial port. Nothing is connected, but test ROMs (e.g. Blargg's) send their
// results out over it, so print each byte that gets "sent" to the console.
#define IO_REG_SERIAL_DATA 0xff01
#define IO_REG_SERIAL_CONTROL 0xff02
#define SERIAL_START_INTERNAL_CLOCK 0x81
static uint8_t serialData = 0;

void requestInterrupt(hardwareRegisters_t* hardwareRegisters, uint8_t flagBit)
{
	hardwareRegisters->interruptFlag |= flagBit;
}

static bool isScreenAddress(uint16_t address)
{
	return (address >= VRAM_START_ADDRESS && address <= VRAM_END_ADDRESS)
		|| (address >= OAM_START_ADDRESS && address <= OAM_END_ADDRESS)
		|| address == IO_REG_LCDC
		|| address == IO_REG_STAT
		|| address == IO_REG_SCY
		|| address == IO_REG_SCX
		|| address == IO_REG_LCDC_Y_POS
		|| address == IO_REG_LYC
		|| address == IO_REG_BGP
		|| address == IO_REG_OBP0
		|| address == IO_REG_OBP1
		|| address == IO_REG_WY
		|| address == IO_REG_WX;
}

static bool isApuAddress(uint16_t address)
{
	return address >= APU_REGISTERS_START_ADDRESS && address <= APU_END_ADDRESS;
}

static void oamDmaTransfer(gameboy_t* gb, uint8_t sourcePage)
{
	uint16_t dmaAddress = sourcePage << 8;

	for (uint16_t i = 0; i < DMA_TRANSFER_LENGTH; i++)
	{
		uint8_t dmaValue =  readByteFromAddress(gb, dmaAddress + i);
		writeByteToAddress(gb, OAM_START_ADDRESS + i, dmaValue);
	}

}

uint16_t readWordFromAddress(gameboy_t* gb, uint16_t adderss) {

	uint8_t loByte = 0;
	uint8_t hiByte = 0;
	loByte = readByteFromAddress(gb, adderss);
	hiByte = readByteFromAddress(gb, adderss+1);
	uint16_t value = (hiByte << 8) | (loByte);
	return value;
}

uint8_t readByteFromAddress(gameboy_t* gb, uint16_t adderss)
{
	uint8_t byte = 0;
	if (adderss <= CART_END_ADDRESS)
	{
		byte = readyByteFromCart(&gb->cart, adderss);
	}
	else if (isScreenAddress(adderss))
	{
		return screenReadByte(&gb->screen, adderss);
	}
	else if (adderss >= CART_RAM_START_ADDRESS && adderss <= CART_RAM_END_ADDRESS)
	{
		return readByteFromCartRam(&gb->cart, adderss);
	}
	else if (adderss >= IO_REG_DIV && adderss <= IO_REG_TAC)
	{
		return timerReadByte(&gb->timer, adderss);
	}
	else if (adderss == IO_REG_JOYPAD)
	{
		return joypadReadByte(&gb->joypad);
	}
	else if (isApuAddress(adderss))
	{
		return apuReadByte(&gb->apu, adderss);
	}
	else if (adderss == IO_REG_INTERRUPT_FLAG)
	{
		return gb->hardwareRegisters.interruptFlag;
	}
	else if (adderss >= INTERNAL_RAM_START_ADDRESS && adderss <= INTERNAL_RAM_END_ADDRESS)
	{
		adderss -= INTERNAL_RAM_START_ADDRESS;
		byte = gb->memory.internalRam[adderss];
	}
	else if (adderss >= HIGH_RAM_START_ADDRESS && adderss <= HIGH_RAM_END_ADDRESS)
	{
		adderss -= HIGH_RAM_START_ADDRESS;
		byte = gb->memory.highRam[adderss];
	}
	else if (adderss == IO_REG_INTERRUPT_ENABLE)
	{
		return gb->hardwareRegisters.interruptEnable;
	}
	else
	{
		TRACE(" [ADRESS NOT IMPLEMENTED] ");
	}

	return byte;
}

void writeWordToAddress(gameboy_t* gb, uint16_t adderss, uint16_t value)
{
	uint8_t loByte = value & 0x00ff;
	uint8_t hiByte = (value >> 8) & 0x00ff;
	writeByteToAddress(gb, adderss, loByte);
	writeByteToAddress(gb, adderss+1, hiByte);

}

void writeByteToAddress(gameboy_t* gb, uint16_t adderss, uint8_t value)
{
	uint8_t byte = 0;
	if (adderss <= CART_END_ADDRESS)
	{
		writeByteToCart(&gb->cart, adderss, value);
	}
	else if (isScreenAddress(adderss))
	{
		screenWriteByte(&gb->screen, adderss, value);
	}
	else if (adderss >= CART_RAM_START_ADDRESS && adderss <= CART_RAM_END_ADDRESS)
	{
		writeByteToCartRam(&gb->cart, adderss, value);
	}
	else if (adderss == IO_REG_DMA)
	{
		oamDmaTransfer(gb, value);
	}
	else if (adderss == IO_REG_SERIAL_DATA)
	{
		serialData = value;
	}
	else if (adderss == IO_REG_SERIAL_CONTROL)
	{
		if (value == SERIAL_START_INTERNAL_CLOCK)
		{
			putchar(serialData);
			fflush(stdout);
		}
	}
	else if (adderss >= INTERNAL_RAM_START_ADDRESS && adderss <= INTERNAL_RAM_END_ADDRESS)
	{

		adderss -= INTERNAL_RAM_START_ADDRESS;
		gb->memory.internalRam[adderss] = value;
	}
	else if (adderss >= IO_REG_DIV && adderss <= IO_REG_TAC)
	{
		timerWriteByte(&gb->timer, adderss, value);
	}
	else if (adderss == IO_REG_JOYPAD)
	{
		joypadWriteByte(&gb->joypad, value);
	}
	else if (isApuAddress(adderss))
	{
		apuWriteByte(&gb->apu, adderss, value);
	}
	else if (adderss == IO_REG_INTERRUPT_FLAG)
	{
		gb->hardwareRegisters.interruptFlag = value;
	}
	else if (adderss >= HIGH_RAM_START_ADDRESS && adderss <= HIGH_RAM_END_ADDRESS)
	{

		adderss -= HIGH_RAM_START_ADDRESS;
		gb->memory.highRam[adderss] = value;
	}
	else if (adderss == IO_REG_INTERRUPT_ENABLE)
	{
		gb->hardwareRegisters.interruptEnable = value;
	}
	else
	{
		TRACE(" [ADRESS NOT IMPLEMENTED] ");
	}
}
