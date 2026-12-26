#import "r2_audio_ios.h"
#import <TargetConditionals.h>

#if TARGET_OS_IPHONE
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <Foundation/Foundation.h>

static AudioUnit g_audio_unit = NULL;
static R2Mixer  *g_mixer = NULL;
static int       g_running = 0;
static id        g_interruption_obs = nil;

static OSStatus r2_render_cb(void *inRefCon,
                             AudioUnitRenderActionFlags *ioActionFlags,
                             const AudioTimeStamp *inTimeStamp,
                             UInt32 inBusNumber,
                             UInt32 inNumberFrames,
                             AudioBufferList *ioData) {
    (void)ioActionFlags;
    (void)inTimeStamp;
    (void)inBusNumber;
    R2Mixer *mx = (R2Mixer *)inRefCon;
    if (!ioData || ioData->mNumberBuffers == 0) return noErr;
    float *out = (float *)ioData->mBuffers[0].mData;
    if (out) {
        r2_mixer_render(mx, out, inNumberFrames);
    }
    return noErr;
}

int r2_audio_ios_start(R2Mixer *mixer) {
    if (!mixer) return -1;
    if (g_running) {
        g_mixer = mixer;
        return 0;
    }
    g_mixer = mixer;

    @autoreleasepool {
        AVAudioSession *session = [AVAudioSession sharedInstance];
        NSError *err = nil;
        [session setCategory:AVAudioSessionCategoryPlayback
                 withOptions:AVAudioSessionCategoryOptionMixWithOthers
                       error:&err];
        [session setPreferredSampleRate:(double)R2_SAMPLE_RATE error:nil];
        [session setPreferredIOBufferDuration:0.0232 error:nil];
        [session setActive:YES error:&err];
        if (err) {
            NSLog(@"[R2Audio] AVAudioSession warning: %@", err);
        }

        if (!g_interruption_obs) {
            g_interruption_obs = [[NSNotificationCenter defaultCenter]
                addObserverForName:AVAudioSessionInterruptionNotification
                            object:session
                             queue:nil
                        usingBlock:^(NSNotification *note) {
                            NSNumber *typeVal = note.userInfo[AVAudioSessionInterruptionTypeKey];
                            if (!typeVal) return;
                            AVAudioSessionInterruptionType t = (AVAudioSessionInterruptionType)[typeVal unsignedIntegerValue];
                            if (t == AVAudioSessionInterruptionTypeBegan) {
                                if (g_audio_unit) AudioOutputUnitStop(g_audio_unit);
                            } else if (t == AVAudioSessionInterruptionTypeEnded) {
                                [[AVAudioSession sharedInstance] setActive:YES error:nil];
                                if (g_audio_unit && g_running) AudioOutputUnitStart(g_audio_unit);
                            }
                        }];
        }
    }

    AudioComponentDescription desc;
    memset(&desc, 0, sizeof(desc));
    desc.componentType = kAudioUnitType_Output;
    desc.componentSubType = kAudioUnitSubType_RemoteIO;
    desc.componentManufacturer = kAudioUnitManufacturer_Apple;

    AudioComponent comp = AudioComponentFindNext(NULL, &desc);
    if (!comp) {
        NSLog(@"[R2Audio] AudioComponentFindNext failed");
        return -2;
    }

    OSStatus st = AudioComponentInstanceNew(comp, &g_audio_unit);
    if (st != noErr || !g_audio_unit) {
        NSLog(@"[R2Audio] AudioComponentInstanceNew failed: %d", (int)st);
        return -3;
    }

    AudioStreamBasicDescription asbd;
    memset(&asbd, 0, sizeof(asbd));
    asbd.mSampleRate       = (Float64)R2_SAMPLE_RATE;
    asbd.mFormatID         = kAudioFormatLinearPCM;
    asbd.mFormatFlags      = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    asbd.mFramesPerPacket  = 1;
    asbd.mChannelsPerFrame = 2;
    asbd.mBitsPerChannel   = 32;
    asbd.mBytesPerFrame    = 8;
    asbd.mBytesPerPacket   = 8;

    st = AudioUnitSetProperty(g_audio_unit,
                              kAudioUnitProperty_StreamFormat,
                              kAudioUnitScope_Input,
                              0,
                              &asbd,
                              sizeof(asbd));
    if (st != noErr) {
        NSLog(@"[R2Audio] StreamFormat failed: %d", (int)st);
        AudioComponentInstanceDispose(g_audio_unit);
        g_audio_unit = NULL;
        return -4;
    }

    AURenderCallbackStruct cb;
    cb.inputProc = r2_render_cb;
    cb.inputProcRefCon = g_mixer;
    st = AudioUnitSetProperty(g_audio_unit,
                              kAudioUnitProperty_SetRenderCallback,
                              kAudioUnitScope_Input,
                              0,
                              &cb,
                              sizeof(cb));
    if (st != noErr) {
        NSLog(@"[R2Audio] SetRenderCallback failed: %d", (int)st);
        AudioComponentInstanceDispose(g_audio_unit);
        g_audio_unit = NULL;
        return -5;
    }

    st = AudioUnitInitialize(g_audio_unit);
    if (st != noErr) {
        NSLog(@"[R2Audio] AudioUnitInitialize failed: %d", (int)st);
        AudioComponentInstanceDispose(g_audio_unit);
        g_audio_unit = NULL;
        return -6;
    }

    st = AudioOutputUnitStart(g_audio_unit);
    if (st != noErr) {
        NSLog(@"[R2Audio] AudioOutputUnitStart failed: %d", (int)st);
        AudioUnitUninitialize(g_audio_unit);
        AudioComponentInstanceDispose(g_audio_unit);
        g_audio_unit = NULL;
        return -7;
    }

    g_running = 1;
    NSLog(@"[R2Audio] AudioUnit RemoteIO started (44100 Hz stereo float32)");
    return 0;
}

void r2_audio_ios_stop(void) {
    g_running = 0;
    if (g_audio_unit) {
        AudioOutputUnitStop(g_audio_unit);
        AudioUnitUninitialize(g_audio_unit);
        AudioComponentInstanceDispose(g_audio_unit);
        g_audio_unit = NULL;
    }
    if (g_interruption_obs) {
        [[NSNotificationCenter defaultCenter] removeObserver:g_interruption_obs];
        g_interruption_obs = nil;
    }
    g_mixer = NULL;
}

void r2_audio_ios_set_suspended(int suspended) {
    if (!g_audio_unit || !g_running) return;
    if (suspended) {
        AudioOutputUnitStop(g_audio_unit);
    } else {
        @autoreleasepool {
            [[AVAudioSession sharedInstance] setActive:YES error:nil];
        }
        AudioOutputUnitStart(g_audio_unit);
    }
}

#else
/* Host macOS test stub */
int  r2_audio_ios_start(R2Mixer *mixer) { (void)mixer; return 0; }
void r2_audio_ios_stop(void) {}
void r2_audio_ios_set_suspended(int suspended) { (void)suspended; }
#endif
