#pragma once

// Ports without a PCM endpoint can omit all sequencer bindings.
#ifndef TELA_SUPPORT_SYNTH
#if !defined(ARDUINO) || TELA_AUDIO_RECORDER || TELA_AUDIO_NS4168
#define TELA_SUPPORT_SYNTH 1
#else
#define TELA_SUPPORT_SYNTH 0
#endif
#endif
