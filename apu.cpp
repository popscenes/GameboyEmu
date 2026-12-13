#include "apu.h"

static void apuTriggerChannel2(apu_t* apu);
static void apuStepChannel2(apu_t* apu, uint8_t cycles);
static uint8_t apuChannel2Output(apu_t* apu);
static float apuMixSample(apu_t* apu);
static void apuStepFrameSequencer(apu_t* apu, uint8_t cycles);
static void apuClockChannel2Length(apu_t* apu);
static void apuClockChannel2Envelope(apu_t* apu);

static uint16_t apuChannel1Period(apu_t* apu);
static void apuTriggerChannel1(apu_t* apu);
static void apuStepChannel1(apu_t* apu, uint8_t cycles);
static uint8_t apuChannel1Output(apu_t* apu);
static void apuClockChannel1Length(apu_t* apu);
static void apuClockChannel1Envelope(apu_t* apu);
static void apuClockChannel1Sweep(apu_t* apu);
static uint16_t apuChannel1SweepCalculate(apu_t* apu);

static uint16_t apuChannel3Period(apu_t* apu);
static void apuTriggerChannel3(apu_t* apu);
static void apuStepChannel3(apu_t* apu, uint8_t cycles);
static uint8_t apuChannel3Output(apu_t* apu);
static void apuClockChannel3Length(apu_t* apu);

static uint32_t apuChannel4Period(apu_t* apu);
static void apuTriggerChannel4(apu_t* apu);
static void apuStepChannel4(apu_t* apu, uint8_t cycles);
static uint8_t apuChannel4Output(apu_t* apu);
static void apuClockChannel4Length(apu_t* apu);
static void apuClockChannel4Envelope(apu_t* apu);

// Bits that always read back as 1 (write-only or unused bits), indexed from NR10
static const uint8_t apuRegisterReadMasks[APU_REGISTER_COUNT] = {
	0x80, 0x3F, 0x00, 0xFF, 0xBF, // NR10-NR14
	0xFF, 0x3F, 0x00, 0xFF, 0xBF, // unused, NR21-NR24
	0x7F, 0xFF, 0x9F, 0xFF, 0xBF, // NR30-NR34
	0xFF, 0xFF, 0x00, 0x00, 0xBF, // unused, NR41-NR44
	0x00, 0x00, 0x70,             // NR50-NR52
};

// 1 = high, 0 = low, for 12.5%, 25%, 50% and 75% duty
static const uint8_t dutyPatterns[DUTY_PATTERN_COUNT][DUTY_PATTERN_STEPS] = {
	{ 0, 0, 0, 0, 0, 0, 0, 1 },
	{ 1, 0, 0, 0, 0, 0, 0, 1 },
	{ 1, 0, 0, 0, 0, 1, 1, 1 },
	{ 0, 1, 1, 1, 1, 1, 1, 0 },
};

// NR32 output level code -> how far to shift the 4-bit sample right.
// 0 = mute (shift 4 leaves nothing), 1 = 100%, 2 = 50%, 3 = 25%
static const uint8_t waveVolumeShifts[4] = { 4, 0, 1, 2 };

// NR43 divisor code (bits 0-2) -> base number of CPU cycles between LFSR steps
static const uint8_t noiseDivisors[NOISE_DIVISOR_COUNT] = { 8, 16, 32, 48, 64, 80, 96, 112 };

void apuInit(apu_t* apu)
{
	APU_REG(apu, IO_REG_NR50) = 0x77;
	APU_REG(apu, IO_REG_NR51) = 0xF3;
	APU_REG(apu, IO_REG_NR52) = NR52_BIT_POWER;
}

void apuStep(apu_t* apu, uint8_t cycles)
{
	apuStepFrameSequencer(apu, cycles);
	apuStepChannel1(apu, cycles);
	apuStepChannel2(apu, cycles);
	apuStepChannel3(apu, cycles);
	apuStepChannel4(apu, cycles);

	apu->sampleCycleAccumulator += cycles * APU_SAMPLE_RATE;
	while (apu->sampleCycleAccumulator >= APU_CLOCK_HZ)
	{
		apu->sampleCycleAccumulator -= APU_CLOCK_HZ;
		if (apu->sampleCount < APU_SAMPLE_BUFFER_SIZE)
		{
			apu->samples[apu->sampleCount] = apuMixSample(apu) * APU_OUTPUT_GAIN;
			apu->sampleCount++;
		}
	}
}

uint8_t apuReadByte(apu_t* apu, uint16_t address)
{
	if (address >= WAVE_RAM_START_ADDRESS && address <= WAVE_RAM_END_ADDRESS)
	{
		return apu->waveRam[address - WAVE_RAM_START_ADDRESS];
	}

	if (address > APU_REGISTERS_END_ADDRESS)
	{
		return 0xFF;
	}

	uint8_t readMask = apuRegisterReadMasks[address - APU_REGISTERS_START_ADDRESS];

	if (address == IO_REG_NR52)
	{
		uint8_t status = APU_REG(apu, IO_REG_NR52) & NR52_BIT_POWER;
		if (apu->channel1.enabled)
		{
			status |= NR52_BIT_CH1_ON;
		}
		if (apu->channel2.enabled)
		{
			status |= NR52_BIT_CH2_ON;
		}
		if (apu->channel3.enabled)
		{
			status |= NR52_BIT_CH3_ON;
		}
		if (apu->channel4.enabled)
		{
			status |= NR52_BIT_CH4_ON;
		}
		return status | readMask;
	}

	return APU_REG(apu, address) | readMask;
}

void apuWriteByte(apu_t* apu, uint16_t address, uint8_t value)
{
	if (address >= WAVE_RAM_START_ADDRESS && address <= WAVE_RAM_END_ADDRESS)
	{
		apu->waveRam[address - WAVE_RAM_START_ADDRESS] = value;
		return;
	}

	if (address > APU_REGISTERS_END_ADDRESS)
	{
		return;
	}

	APU_REG(apu, address) = value;

	if (address == IO_REG_NR11)
	{
		apu->channel1.lengthCounter = PULSE_LENGTH_MAX - (value & NRX1_LENGTH_MASK);
	}

	if (address == IO_REG_NR12)
	{
		if ((value & NRX2_DAC_MASK) == 0)
		{
			apu->channel1.enabled = false;
		}
	}

	if (address == IO_REG_NR14 && (value & NRX4_TRIGGER_BIT))
	{
		apuTriggerChannel1(apu);
	}

	if (address == IO_REG_NR21)
	{
		// TODO (you): reload channel2.lengthCounter from the low 6 bits of value
		apu->channel2.lengthCounter = PULSE_LENGTH_MAX - (value & NRX1_LENGTH_MASK);
	}

	if (address == IO_REG_NR22)
	{
		// TODO (you): if the DAC bits (NRX2_DAC_MASK) are all zero, disable channel 2
		if ((value & NRX2_DAC_MASK) == 0)
		{
			apu->channel2.enabled = false;
		}
	}

	if (address == IO_REG_NR24 && (value & NRX4_TRIGGER_BIT))
	{
		apuTriggerChannel2(apu);
	}

	if (address == IO_REG_NR30)
	{
		if ((value & NR30_DAC_BIT) == 0)
		{
			apu->channel3.enabled = false;
		}
	}

	if (address == IO_REG_NR31)
	{
		apu->channel3.lengthCounter = WAVE_LENGTH_MAX - value;
	}

	if (address == IO_REG_NR34 && (value & NRX4_TRIGGER_BIT))
	{
		apuTriggerChannel3(apu);
	}

	if (address == IO_REG_NR41)
	{
		apu->channel4.lengthCounter = PULSE_LENGTH_MAX - (value & NRX1_LENGTH_MASK);
	}

	if (address == IO_REG_NR42)
	{
		if ((value & NRX2_DAC_MASK) == 0)
		{
			apu->channel4.enabled = false;
		}
	}

	if (address == IO_REG_NR44 && (value & NRX4_TRIGGER_BIT))
	{
		apuTriggerChannel4(apu);
	}
}

static uint16_t apuChannel2Period(apu_t* apu)
{
	uint8_t nr23 = APU_REG(apu, IO_REG_NR23);
	uint8_t nr24 = APU_REG(apu, IO_REG_NR24);
	uint16_t frequency = (nr24 & NRX4_FREQUENCY_HIGH_MASK) << 8 | nr23;
	return (FREQUENCY_TIMER_BASE - frequency) * PULSE_FREQUENCY_TIMER_MULTIPLIER;
}

static void apuTriggerChannel2(apu_t* apu)
{
	uint8_t nr22 = APU_REG(apu, IO_REG_NR22);

	apu->channel2.enabled = true;
	if ((nr22 & NRX2_DAC_MASK) == 0)
	{
		apu->channel2.enabled = false;
	}
	apu->channel2.volume = (nr22 & NRX2_VOLUME_MASK) >> NRX2_VOLUME_SHIFT;
	apu->channel2.frequencyTimer = apuChannel2Period(apu);
	if (apu->channel2.lengthCounter == 0)
	{
		apu->channel2.lengthCounter = PULSE_LENGTH_MAX;
	}

	apu->channel2.envelopeTimer = (nr22 & NRX2_ENVELOPE_PERIOD_MASK);
}

static void apuStepChannel2(apu_t* apu, uint8_t cycles)
{
	uint8_t remainingCycles = cycles;
	while (remainingCycles > 0)
	{

		if (apu->channel2.frequencyTimer <= remainingCycles)
		{
			remainingCycles -= apu->channel2.frequencyTimer;
			apu->channel2.frequencyTimer = apuChannel2Period(apu);
			apu->channel2.dutyStep++;
			if (apu->channel2.dutyStep > 7)
			{
				apu->channel2.dutyStep = 0;
			}
		}
		else
		{
			apu->channel2.frequencyTimer -= remainingCycles;
			remainingCycles = 0;
		}
	}
}

static uint8_t apuChannel2Output(apu_t* apu)
{
	if (!apu->channel2.enabled)
	{
		return 0;
	}

	uint8_t nr21 = APU_REG(apu, IO_REG_NR21);
	uint8_t duty = (nr21 & NRX1_DUTY_MASK) >> NRX1_DUTY_SHIFT;

	if (dutyPatterns[duty][apu->channel2.dutyStep] == 1)
	{
		return apu->channel2.volume;
	}

	return 0;
}

static float apuMixSample(apu_t* apu)
{
	
	return (apuChannel2Output(apu) + apuChannel1Output(apu) + apuChannel3Output(apu) + apuChannel4Output(apu)) / (float)(CHANNEL_MAX_VOLUME*4);
}

// Called every instruction. Every FRAME_SEQUENCER_PERIOD cycles, advance
// frameSequencerStep (0-7, wrapping) and clock length on even steps,
// envelope on step 7.
static void apuStepFrameSequencer(apu_t* apu, uint8_t cycles)
{
	uint8_t remainCycles = cycles;
	
	if (apu->frameSequencerCycles + remainCycles < FRAME_SEQUENCER_PERIOD)
	{
		apu->frameSequencerCycles += remainCycles;
		return;
	}

	apu->frameSequencerCycles = (apu->frameSequencerCycles + remainCycles) - FRAME_SEQUENCER_PERIOD;

	if (apu->frameSequencerStep % 2 == 0)
	{
		apuClockChannel2Length(apu);
		apuClockChannel1Length(apu);
		apuClockChannel3Length(apu);
		apuClockChannel4Length(apu);
	}
	if (apu->frameSequencerStep == 7)
	{
		apuClockChannel2Envelope(apu);
		apuClockChannel1Envelope(apu);
		apuClockChannel4Envelope(apu);
	}

	if (apu->frameSequencerStep == 2 || apu->frameSequencerStep == 6)
	{
		apuClockChannel1Sweep(apu);
	}

	apu->frameSequencerStep++;
	if (apu->frameSequencerStep > 7)
	{
		apu->frameSequencerStep = 0;
	}

	
	
}

// 256 Hz. If length is enabled in NR24, count down and turn the channel off at 0.
static void apuClockChannel2Length(apu_t* apu)
{
	uint8_t nr24 = APU_REG(apu, IO_REG_NR24);
	if ((nr24 & NRX4_LENGTH_ENABLE_BIT) && apu->channel2.lengthCounter > 0)
	{
		apu->channel2.lengthCounter--;
		if (apu->channel2.lengthCounter == 0)
		{
			apu->channel2.enabled = false;
		}
	}

	
}

// 64 Hz. Step volume up or down by 1 every NR22-period clocks.
static void apuClockChannel2Envelope(apu_t* apu)
{
	uint8_t nr22 = APU_REG(apu, IO_REG_NR22);
	uint8_t period = (nr22 & NRX2_ENVELOPE_PERIOD_MASK);
	if (period == 0)
	{
		return;
	}

	apu->channel2.envelopeTimer--;
	if (apu->channel2.envelopeTimer == 0)
	{
		apu->channel2.envelopeTimer = period;
		if (nr22 & NRX2_ENVELOPE_INCREASE_BIT)
		{
			apu->channel2.volume++;
			if (apu->channel2.volume > CHANNEL_MAX_VOLUME)
			{
				apu->channel2.volume = CHANNEL_MAX_VOLUME;
			}
		}
		else
		{
			if (apu->channel2.volume >  0)
			{
				apu->channel2.volume--;
			}
		}
	}
}

// ---------------- Channel 1: pulse + frequency sweep ----------------
// Same as channel 2, but using NR11-NR14, plus the sweep unit (NR10).

static uint16_t apuChannel1Period(apu_t* apu)
{
	uint8_t nr13 = APU_REG(apu, IO_REG_NR13);
	uint8_t nr14 = APU_REG(apu, IO_REG_NR14);
	uint16_t frequency = (nr14 & NRX4_FREQUENCY_HIGH_MASK) << 8 | nr13;
	return (FREQUENCY_TIMER_BASE - frequency) * PULSE_FREQUENCY_TIMER_MULTIPLIER;
}

static void apuTriggerChannel1(apu_t* apu)
{
	uint8_t nr12 = APU_REG(apu, IO_REG_NR12);
	uint8_t nr10 = APU_REG(apu, IO_REG_NR10);
	uint8_t nr13 = APU_REG(apu, IO_REG_NR13);
	uint8_t nr14 = APU_REG(apu, IO_REG_NR14);

	

	apu->channel1.enabled = true;
	if ((nr12 & NRX2_DAC_MASK) == 0)
	{
		apu->channel1.enabled = false;
	}
	apu->channel1.volume = (nr12 & NRX2_VOLUME_MASK) >> NRX2_VOLUME_SHIFT;
	apu->channel1.frequencyTimer = apuChannel1Period(apu);
	if (apu->channel1.lengthCounter == 0)
	{
		apu->channel1.lengthCounter = PULSE_LENGTH_MAX;
	}

	apu->channel1.envelopeTimer = (nr12 & NRX2_ENVELOPE_PERIOD_MASK);

	uint8_t period = (nr10 & NR10_SWEEP_PERIOD_MASK) >> NR10_SWEEP_PERIOD_SHIFT;
	uint8_t shift = nr10 & NR10_SWEEP_SHIFT_MASK;

	apu->sweepShadowFrequency = (nr14 & NRX4_FREQUENCY_HIGH_MASK) << 8 | nr13;

	if (period == 0)
	{
		apu->sweepTimer = SWEEP_PERIOD_ZERO_RELOAD;
	}
	else
	{
		apu->sweepTimer = period;
	}

	apu->sweepEnabled = false;
	if (shift > 0 || period > 0)
	{
		apu->sweepEnabled = true;
	}

	if (shift > 0)
	{
		apuChannel1SweepCalculate(apu);
	}
}

static void apuStepChannel1(apu_t* apu, uint8_t cycles)
{
	uint8_t remainingCycles = cycles;
	while (remainingCycles > 0)
	{

		if (apu->channel1.frequencyTimer <= remainingCycles)
		{
			remainingCycles -= apu->channel1.frequencyTimer;
			apu->channel1.frequencyTimer = apuChannel1Period(apu);
			apu->channel1.dutyStep++;
			if (apu->channel1.dutyStep > 7)
			{
				apu->channel1.dutyStep = 0;
			}
		}
		else
		{
			apu->channel1.frequencyTimer -= remainingCycles;
			remainingCycles = 0;
		}
	}
}

static uint8_t apuChannel1Output(apu_t* apu)
{
	if (!apu->channel1.enabled)
	{
		return 0;
	}

	uint8_t nr11 = APU_REG(apu, IO_REG_NR11);
	uint8_t duty = (nr11 & NRX1_DUTY_MASK) >> NRX1_DUTY_SHIFT;

	if (dutyPatterns[duty][apu->channel1.dutyStep] == 1)
	{
		return apu->channel1.volume;
	}

	return 0;
}

static void apuClockChannel1Length(apu_t* apu)
{
	uint8_t nr14 = APU_REG(apu, IO_REG_NR14);
	if ((nr14 & NRX4_LENGTH_ENABLE_BIT) && apu->channel1.lengthCounter > 0)
	{
		apu->channel1.lengthCounter--;
		if (apu->channel1.lengthCounter == 0)
		{
			apu->channel1.enabled = false;
		}
	}
}

static void apuClockChannel1Envelope(apu_t* apu)
{
	uint8_t nr12 = APU_REG(apu, IO_REG_NR12);
	uint8_t period = (nr12 & NRX2_ENVELOPE_PERIOD_MASK);
	if (period == 0)
	{
		return;
	}

	apu->channel1.envelopeTimer--;
	if (apu->channel1.envelopeTimer == 0)
	{
		apu->channel1.envelopeTimer = period;
		if (nr12 & NRX2_ENVELOPE_INCREASE_BIT)
		{
			apu->channel1.volume++;
			if (apu->channel1.volume > CHANNEL_MAX_VOLUME)
			{
				apu->channel1.volume = CHANNEL_MAX_VOLUME;
			}
		}
		else
		{
			if (apu->channel1.volume > 0)
			{
				apu->channel1.volume--;
			}
		}
	}
}

// 128 Hz (frame sequencer steps 2 and 6).
static void apuClockChannel1Sweep(apu_t* apu)
{
	uint8_t nr10 = APU_REG(apu, IO_REG_NR10);
	uint8_t shift = nr10 & NR10_SWEEP_SHIFT_MASK;
	uint8_t period = (nr10 & NR10_SWEEP_PERIOD_MASK) >> NR10_SWEEP_PERIOD_SHIFT;

	if (apu->sweepTimer > 0) {
		apu->sweepTimer--;
	}
	if (apu->sweepTimer == 0) {
		if (period == 0)
		{
			apu->sweepTimer = SWEEP_PERIOD_ZERO_RELOAD;
		}
		else
		{
			apu->sweepTimer = period;
		}
		
		if (apu->sweepEnabled && period != 0)
		{
			uint16_t newFreq = apuChannel1SweepCalculate(apu);
			if (newFreq <= FREQUENCY_MAX && shift != 0)
			{
				apu->sweepShadowFrequency = newFreq;
				APU_REG(apu, IO_REG_NR13) = newFreq & 0xFF;
				APU_REG(apu, IO_REG_NR14) = (APU_REG(apu, IO_REG_NR14) & ~NRX4_FREQUENCY_HIGH_MASK) | newFreq >> 8;
				apuChannel1SweepCalculate(apu);
			}
		}
	}
}

// Returns shadow +/- (shadow >> shift). Disables channel 1 if the result is over FREQUENCY_MAX.
static uint16_t apuChannel1SweepCalculate(apu_t* apu)
{
	uint8_t nr10 = APU_REG(apu, IO_REG_NR10);
	uint8_t shift = nr10 & NR10_SWEEP_SHIFT_MASK;
	bool decrease = (nr10 & NR10_SWEEP_DECREASE_BIT) != 0;

	uint16_t delta = apu->sweepShadowFrequency >> shift;

	uint16_t newFreq = apu->sweepShadowFrequency - delta;
	if (!decrease)
	{
		newFreq = apu->sweepShadowFrequency + delta;
	}


	if (newFreq > FREQUENCY_MAX)
	{
		apu->channel1.enabled = false;
	}
	return newFreq;
}
// ---------------- Channel 3: wave ----------------
// Plays 32 4-bit samples from wave RAM (FF30-FF3F) instead of a duty pattern.
// No envelope: volume is a fixed shift chosen by NR32.

// Same idea as the pulse period, but x2 instead of x4 (WAVE_FREQUENCY_TIMER_MULTIPLIER).
static uint16_t apuChannel3Period(apu_t* apu)
{
	uint8_t nr33 = APU_REG(apu, IO_REG_NR33);
	uint8_t nr34 = APU_REG(apu, IO_REG_NR34);
	uint16_t frequency = (nr34 & NRX4_FREQUENCY_HIGH_MASK) << 8 | nr33;
	return (FREQUENCY_TIMER_BASE - frequency) * WAVE_FREQUENCY_TIMER_MULTIPLIER;
	return 0;
}

static void apuTriggerChannel3(apu_t* apu)
{
	uint8_t nr30 = APU_REG(apu, IO_REG_NR30);

	apu->channel3.enabled = true;
	if ((nr30 & NR30_DAC_BIT) == 0)
	{
		apu->channel3.enabled = false;
	}
	apu->channel3.frequencyTimer = apuChannel3Period(apu);
	apu->channel3.position = 0;
	if (apu->channel3.lengthCounter == 0)
	{
		apu->channel3.lengthCounter = WAVE_LENGTH_MAX;
	}
}

// Same loop as the pulse channels, but steps position through 0-31 instead of dutyStep 0-7.
static void apuStepChannel3(apu_t* apu, uint8_t cycles)
{
	uint8_t remainingCycles = cycles;
	while (remainingCycles > 0)
	{

		if (apu->channel3.frequencyTimer <= remainingCycles)
		{
			remainingCycles -= apu->channel3.frequencyTimer;
			apu->channel3.frequencyTimer = apuChannel3Period(apu);
			apu->channel3.position++;
			if (apu->channel3.position >= WAVE_SAMPLE_COUNT)
			{
				apu->channel3.position = 0;
			}
		}
		else
		{
			apu->channel3.frequencyTimer -= remainingCycles;
			remainingCycles = 0;
		}
	}
}

// Reads the current 4-bit sample from wave RAM and applies the NR32 volume shift.
static uint8_t apuChannel3Output(apu_t* apu)
{
	if (!apu->channel3.enabled) {
		return 0;
	}

	uint8_t nr32 = APU_REG(apu, IO_REG_NR32);
	uint8_t sample = apu->waveRam[apu->channel3.position/2];
	if (apu->channel3.position % 2 == 0)
	{
		sample = sample >> 4;
	}
	else
	{
		sample = (sample & 0x0F);
	}

	uint8_t  volumeShift = (nr32 & NR32_OUTPUT_LEVEL_MASK) >> NR32_OUTPUT_LEVEL_SHIFT;

	return sample >> waveVolumeShifts[volumeShift];
}

// 256 Hz. Same as the pulse length clock, using NR34.
static void apuClockChannel3Length(apu_t* apu)
{
	uint8_t nr34 = APU_REG(apu, IO_REG_NR34);
	if ((nr34 & NRX4_LENGTH_ENABLE_BIT) && apu->channel3.lengthCounter > 0)
	{
		apu->channel3.lengthCounter--;
		if (apu->channel3.lengthCounter == 0)
		{
			apu->channel3.enabled = false;
		}
	}
}
// ---------------- Channel 4: noise ----------------
// Same volume envelope and length as the pulse channels, but instead of a duty
// pattern the output comes from a pseudo-random shift register (the LFSR).

// noiseDivisors[divisor code] << clock shift, both from NR43.
static uint32_t apuChannel4Period(apu_t* apu)
{
	uint8_t nr43 = APU_REG(apu, IO_REG_NR43);
	uint32_t period = noiseDivisors[nr43 & NR43_DIVISOR_CODE_MASK] << ((nr43 & NR43_CLOCK_SHIFT_MASK) >> NR43_CLOCK_SHIFT_SHIFT);
	return period;
}

static void apuTriggerChannel4(apu_t* apu)
{
	uint8_t nr42 = APU_REG(apu, IO_REG_NR42);

	apu->channel4.enabled = true;
	if ((nr42 & NRX2_DAC_MASK) == 0)
	{
		apu->channel4.enabled = false;
	}
	apu->channel4.volume = (nr42 & NRX2_VOLUME_MASK) >> NRX2_VOLUME_SHIFT;
	apu->channel4.frequencyTimer = apuChannel4Period(apu);
	if (apu->channel4.lengthCounter == 0)
	{
		apu->channel4.lengthCounter = PULSE_LENGTH_MAX;
	}

	apu->channel4.envelopeTimer = (nr42 & NRX2_ENVELOPE_PERIOD_MASK);
	apu->channel4.lfsr = LFSR_INITIAL;
}

// Same timer loop as the other channels, but each time the timer runs out,
// step the LFSR once instead of advancing a position.
static void apuStepChannel4(apu_t* apu, uint8_t cycles)
{
	uint8_t nr43 = APU_REG(apu, IO_REG_NR43);

	uint8_t remainingCycles = cycles;
	while (remainingCycles > 0)
	{

		if (apu->channel4.frequencyTimer <= remainingCycles)
		{
			remainingCycles -= apu->channel4.frequencyTimer;
			apu->channel4.frequencyTimer = apuChannel4Period(apu);
			uint8_t feedback = (apu->channel4.lfsr & 1) ^ ((apu->channel4.lfsr >> 1) & 1);
			apu->channel4.lfsr >>= 1;
			apu->channel4.lfsr |= feedback << LFSR_TOP_BIT;
			if (nr43 & NR43_WIDTH_MODE_BIT)
			{
				apu->channel4.lfsr &= ~(1 << LFSR_WIDTH_7_BIT);      // clear bit 6
				apu->channel4.lfsr |= feedback << LFSR_WIDTH_7_BIT;  // set it to feedback
			}
		}
		else
		{
			apu->channel4.frequencyTimer -= remainingCycles;
			remainingCycles = 0;
		}
	}
}

// High (volume) when bit 0 of the LFSR is 0, low (0) when it's 1.
static uint8_t apuChannel4Output(apu_t* apu)
{
	if (apu->channel4.enabled && ((apu->channel4.lfsr & 1) == 0))
	{
		return apu->channel4.volume;
	}
	return 0;
}

// 256 Hz. Same as the pulse length clock, using NR44.
static void apuClockChannel4Length(apu_t* apu)
{
	uint8_t nr44 = APU_REG(apu, IO_REG_NR44);
	if ((nr44 & NRX4_LENGTH_ENABLE_BIT) && apu->channel4.lengthCounter > 0)
	{
		apu->channel4.lengthCounter--;
		if (apu->channel4.lengthCounter == 0)
		{
			apu->channel4.enabled = false;
		}
	}
}

// 64 Hz. Same as the pulse envelope clock, using NR42.
static void apuClockChannel4Envelope(apu_t* apu)
{
	uint8_t nr42 = APU_REG(apu, IO_REG_NR42);
	uint8_t period = (nr42 & NRX2_ENVELOPE_PERIOD_MASK);
	if (period == 0)
	{
		return;
	}

	apu->channel4.envelopeTimer--;
	if (apu->channel4.envelopeTimer == 0)
	{
		apu->channel4.envelopeTimer = period;
		if (nr42 & NRX2_ENVELOPE_INCREASE_BIT)
		{
			apu->channel4.volume++;
			if (apu->channel4.volume > CHANNEL_MAX_VOLUME)
			{
				apu->channel4.volume = CHANNEL_MAX_VOLUME;
			}
		}
		else
		{
			if (apu->channel4.volume > 0)
			{
				apu->channel4.volume--;
			}
		}
	}
}