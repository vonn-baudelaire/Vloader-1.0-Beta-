#ifndef _IAUDIO
#define _IAUDIO

#include <stddef.h>

#define AUDIO_INTERFACE_STR "AMLAudio"

typedef struct AudioSound* AudioSoundHandle;
typedef struct AudioVoice* AudioVoiceHandle;

enum eAudioEndReason
{
    AUDIO_END_FINISHED = 0, 
    AUDIO_END_STOPPED,      
    AUDIO_END_UNLOADED,     
    AUDIO_END_LOAD_FAILED,  
};


typedef void (*AudioLoadedFn)(AudioSoundHandle hSound, bool bSuccess, void* pUserData);
typedef void (*AudioUnloadedFn)(AudioSoundHandle hSound, void* pUserData);
typedef void (*AudioVoiceEndFn)(AudioVoiceHandle hVoice, eAudioEndReason reason, void* pUserData);
typedef void (*AudioVoicePausedFn)(AudioVoiceHandle hVoice, void* pUserData);
typedef void (*AudioVoiceResumedFn)(AudioVoiceHandle hVoice, void* pUserData);

class IAudio
{
public:
    virtual AudioSoundHandle LoadFromFile(const char* szPath, AudioLoadedFn fnLoaded = NULL, void* pUserData = NULL) = 0; 
    virtual AudioSoundHandle LoadFromMemory(const void* pData, size_t size, AudioLoadedFn fnLoaded = NULL, void* pUserData = NULL) = 0; 
    virtual AudioSoundHandle LoadFromMemoryNoCopy(const void* pData, size_t size, AudioLoadedFn fnLoaded = NULL, void* pUserData = NULL) = 0; 
    virtual AudioSoundHandle LoadStreamFromFile(const char* szPath, AudioLoadedFn fnLoaded = NULL, void* pUserData = NULL) = 0; 
    virtual void             Unload(AudioSoundHandle hSound) = 0;
    virtual bool             IsLoaded(AudioSoundHandle hSound) = 0;
    virtual void             SetUnloadedCallback(AudioSoundHandle hSound, AudioUnloadedFn fnUnloaded, void* pUserData = NULL) = 0;
    virtual void             SetVoiceEndCallback(AudioSoundHandle hSound, AudioVoiceEndFn fnVoiceEnd, void* pUserData = NULL) = 0; 
    virtual void             SetVoicePausedCallback(AudioSoundHandle hSound, AudioVoicePausedFn fnVoicePaused, void* pUserData = NULL) = 0;
    virtual void             SetVoiceResumedCallback(AudioSoundHandle hSound, AudioVoiceResumedFn fnVoiceResumed, void* pUserData = NULL) = 0;
    virtual AudioVoiceHandle Play(AudioSoundHandle hSound, float fVolume = 1.0f, bool bLoop = false) = 0; 
    virtual void             Stop(AudioVoiceHandle hVoice, float fDelay = 0.0f) = 0; 
    virtual void             Pause(AudioVoiceHandle hVoice, float fDelay = 0.0f) = 0; 
    virtual void             Resume(AudioVoiceHandle hVoice) = 0;
    virtual bool             IsPlaying(AudioVoiceHandle hVoice) = 0; 
    virtual bool             IsPaused(AudioVoiceHandle hVoice) = 0;
    virtual float            GetStopDelay(AudioVoiceHandle hVoice) = 0; 
    virtual float            GetPauseDelay(AudioVoiceHandle hVoice) = 0; 
    virtual void             SetVolume(AudioVoiceHandle hVoice, float fVolume) = 0;
    virtual void             SetGlobalVolume(float fVolume) = 0;
    virtual float            GetGlobalVolume() = 0;
};

#endif 
