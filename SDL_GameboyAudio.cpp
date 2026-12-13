#include "SDL_GameboyAudio.h"

// How much audio to keep queued ahead of the sound card, in milliseconds.
// Bigger is safer against stutters but adds delay between game and speaker.
// About 3 frames' worth.
#define AUDIO_TARGET_QUEUED_MS 50

bool GameBoyAudioInit(SDL_GameBoyAudio_t* audio, int sampleRate)
{
	audio->device = 0;
	audio->sampleRate = sampleRate;

	if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
	{
		SDL_Log("SDL_InitSubSystem(audio) failed: %s", SDL_GetError());
		return false;
	}

	SDL_AudioSpec want;
	SDL_zero(want);
	want.freq = sampleRate;
	want.format = AUDIO_F32SYS;
	want.channels = 1;
	want.samples = 1024;
	want.callback = NULL;

	audio->device = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
	if (audio->device == 0)
	{
		SDL_Log("SDL_OpenAudioDevice failed: %s", SDL_GetError());
		return false;
	}

	SDL_PauseAudioDevice(audio->device, 0);
	return true;
}

void GameBoyAudioQueue(SDL_GameBoyAudio_t* audio, const float* samples, uint32_t sampleCount)
{
	if (audio->device == 0 || sampleCount == 0)
	{
		return;
	}

	SDL_QueueAudio(audio->device, samples, sampleCount * sizeof(float));
}

bool GameBoyAudioIsActive(SDL_GameBoyAudio_t* audio)
{
	return audio->device != 0;
}

// Blocks until the queue has dropped back to the target. The emulator produces
// audio exactly as fast as the sound card plays it, so the two never drift apart.
// If the queue is already below target (startup, or after a slow frame), this
// returns immediately and the emulator runs flat out until it catches up.
void GameBoyAudioWaitForSpace(SDL_GameBoyAudio_t* audio)
{
	uint32_t targetBytes = (audio->sampleRate * AUDIO_TARGET_QUEUED_MS / 1000) * sizeof(float);
	while (SDL_GetQueuedAudioSize(audio->device) > targetBytes)
	{
		SDL_Delay(1);
	}
}

void GameBoyAudioShutdown(SDL_GameBoyAudio_t* audio)
{
	if (audio->device != 0)
	{
		SDL_CloseAudioDevice(audio->device);
		audio->device = 0;
	}
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
}