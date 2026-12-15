#define _DEFAULT_SOURCE
#include <SDL2/SDL.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif


/* Shared runtime controls. Each generator keeps its own synthesis functions. */
static volatile sig_atomic_t g_running = 1;
static volatile sig_atomic_t g_white_noise_enabled = 0;
static volatile sig_atomic_t g_fire_enabled = 0;
static volatile sig_atomic_t g_water_enabled = 0;
static volatile sig_atomic_t g_wind_enabled = 0;
static volatile sig_atomic_t g_earth_enabled = 0;
static volatile sig_atomic_t g_bamboo_enabled = 0;
static volatile sig_atomic_t g_birds_enabled = 0;
static volatile sig_atomic_t g_rain_enabled = 0;

static void handle_sigint(int sig) {
  (void)sig;
  g_running = 0;
}


/* Independent procedural footsteps engine (from footsteps.c). */



#define STEP_SAMPLE_RATE 48000
#define STEP_CHANNELS 2
#define STEP_MAX_VOICES 12
#define STEP_PI 3.14159265358979323846f

/* =====================================================
   USER CONTROLS
===================================================== */

/* Higher = slower walking */
#define WALK_SPEED 2.0f

/* Overall footstep volume: 0.0 - 2.0 */
#define STEP_VOLUME 0.15f

/* Impact body and resonance */
#define THUMP_VOLUME 0.55f
#define TOE_VOLUME 0.12f

/* Shorter values produce drier footsteps */
#define CONTACT_DECAY 0.008f
#define STEP_MIN_DURATION 0.12f
#define STEP_MAX_DURATION 0.20f

/* =====================================================
   SURFACES
===================================================== */

typedef enum {
    GRAVEL,
    SAND
} StepSurface;

typedef struct {
    float thump;
    float resonance;
    float noise;
    float grit;
    float scrape;
    float decay;
    float brightness;
    float volume;
} StepSurfaceParams;

typedef struct {
    int active;
    int age;
    int duration;

    float phase;
    float frequency;
    float volume;
    float pan;

    float thump;
    float resonance;
    float noise_amount;
    float grit;
    float scrape;
    float decay;
    float brightness;

    float noise_lp;
    float scrape_lp;
} StepVoice;

typedef struct {
    StepVoice voices[STEP_MAX_VOICES];

    uint32_t rng;

    int next_step;
    int left_foot;

    float cadence;
    float cadence_target;

    uint64_t total_steps;
} StepEngine;

static struct termios old_terminal;
static int old_flags;
static int terminal_active = 0;

/* =====================================================
   RANDOM GENERATOR
===================================================== */

static uint32_t step_random_u32(StepEngine *e)
{
    uint32_t x = e->rng;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    e->rng = x;

    return x;
}

static float step_random_float(StepEngine *e)
{
    return (step_random_u32(e) & 0xFFFFFF) / 16777216.0f;
}

static float step_random_range(StepEngine *e, float min, float max)
{
    return min + step_random_float(e) * (max - min);
}

static float step_clampf(float x, float min, float max)
{
    if (x < min) return min;
    if (x > max) return max;
    return x;
}

/* =====================================================
   SURFACE CHARACTERISTICS
===================================================== */

static StepSurfaceParams step_get_surface_params(StepEngine *e, StepSurface s)
{
    StepSurfaceParams p;

    switch (s) {
        case GRAVEL:
            /* Loose stones: sharper crunch, many small granular contacts. */
            p = (StepSurfaceParams){
                0.58f, 0.24f, 0.78f, 1.00f,
                0.72f, 0.038f, 0.90f, 0.78f
            };
            break;

        case SAND:
            /* Soft packed sand: muted impact, fine hiss and longer scuff. */
            p = (StepSurfaceParams){
                0.48f, 0.16f, 0.58f, 0.30f,
                0.82f, 0.052f, 0.30f, 0.76f
            };
            break;

        default:
            memset(&p, 0, sizeof(p));
            break;
    }

    p.thump *= step_random_range(e, 0.78f, 1.20f);
    p.resonance *= step_random_range(e, 0.75f, 1.25f);
    p.noise *= step_random_range(e, 0.75f, 1.30f);
    p.grit *= step_random_range(e, 0.65f, 1.40f);
    p.scrape *= step_random_range(e, 0.70f, 1.35f);
    p.decay *= step_random_range(e, 0.80f, 1.25f);
    p.volume *= step_random_range(e, 0.78f, 1.12f);

    return p;
}

/* =====================================================
   RANDOM SURFACE SELECTION
===================================================== */

static StepSurface step_random_surface(StepEngine *e)
{
    /* The footsteps generator now walks on sand or gravel only. */
    return step_random_float(e) < 0.50f ? GRAVEL : SAND;
}

/* =====================================================
   FOOTSTEP GENERATION
===================================================== */

static void step_trigger_footstep(StepEngine *e)
{
    int index = -1;

    for (int i = 0; i < STEP_MAX_VOICES; i++) {

        if (!e->voices[i].active) {
            index = i;
            break;
        }
    }

    if (index < 0) {

        index = 0;

        for (int i = 1; i < STEP_MAX_VOICES; i++) {

            if (e->voices[i].age > e->voices[index].age)
                index = i;
        }
    }

    StepVoice *v = &e->voices[index];

    StepSurface surface = step_random_surface(e);

    StepSurfaceParams p = step_get_surface_params(e, surface);

    memset(v, 0, sizeof(*v));

    v->active = 1;
    v->age = 0;

    v->duration = (int)(
        STEP_SAMPLE_RATE *
        step_random_range(e, STEP_MIN_DURATION, STEP_MAX_DURATION)
    );

    v->thump = p.thump;
    v->resonance = p.resonance;
    v->noise_amount = p.noise;
    v->grit = p.grit;
    v->scrape = p.scrape;
    v->decay = p.decay;
    v->brightness = p.brightness;

    v->frequency = step_random_range(e, 43.0f, 76.0f);

    v->volume = p.volume *
                step_random_range(e, 0.75f, 1.18f) *
                STEP_VOLUME;

    float foot_pan = e->left_foot ? -0.28f : 0.28f;

    v->pan = foot_pan + step_random_range(e, -0.12f, 0.12f);

    e->left_foot = !e->left_foot;

    e->total_steps++;
}

/* =====================================================
   FOOTSTEP SYNTHESIS
===================================================== */

static float step_render_voice(StepEngine *e, StepVoice *v)
{
    if (!v->active)
        return 0.0f;

    float t = (float)v->age / STEP_SAMPLE_RATE;

    float noise = step_random_range(e, -1.0f, 1.0f);

    float sample = 0.0f;

    /* 1. Short low-frequency impact */

    float thump_env = expf(-t / v->decay);

    float thump_freq = v->frequency *
        (1.0f + 0.12f * expf(-t * 35.0f));

    v->phase += 2.0f * STEP_PI * thump_freq / STEP_SAMPLE_RATE;

    if (v->phase > 2.0f * STEP_PI)
        v->phase -= 2.0f * STEP_PI;

    float thump = sinf(v->phase) *
                  thump_env *
                  v->thump *
                  THUMP_VOLUME;

    /* 2. Short heel-to-toe impact */

    float toe_delay = 0.045f;

    float toe_t = t - toe_delay;

    float toe = 0.0f;

    if (toe_t > 0.0f) {

        float toe_env = expf(-toe_t / (v->decay * 0.65f));

        toe = sinf(
            2.0f * STEP_PI * (v->frequency * 1.42f) * toe_t
        ) * toe_env * TOE_VOLUME;
    }

    /* 3. Short contact noise */

    v->noise_lp +=
        (0.10f + v->brightness * 0.17f) *
        (noise - v->noise_lp);

    float high_noise = noise - v->noise_lp;

    float contact_env = expf(-t / CONTACT_DECAY);

    float contact = high_noise *
                    contact_env *
                    v->noise_amount;

    /* 4. StepSurface grit */

    float grit_env = expf(-t / 0.045f);

    float grit = noise *
                 grit_env *
                 v->grit *
                 0.28f;

    /* 5. Short foot scuff */

    float scrape_start = 0.035f;
    float scrape_end = 0.14f;

    float scrape_env = 0.0f;

    if (t > scrape_start && t < scrape_end) {

        float progress = (t - scrape_start) /
                         (scrape_end - scrape_start);

        float attack = fminf(progress * 12.0f, 1.0f);

        float release = 1.0f - progress;

        scrape_env = attack * release * release;
    }

    v->scrape_lp += 0.20f * (noise - v->scrape_lp);

    float scrape_noise = noise - v->scrape_lp * 0.65f;

    float scrape = scrape_noise *
                   scrape_env *
                   v->scrape *
                   0.50f;

    /* Combine */

    sample += thump * 0.75f;
    sample += toe;
    sample += contact * 0.48f;
    sample += grit * 0.35f;
    sample += scrape;

    sample *= v->volume;

    v->age++;

    if (v->age >= v->duration)
        v->active = 0;

    return sample;
}

/* =====================================================
   WALKING CADENCE
===================================================== */

static int step_next_interval(StepEngine *e)
{
    if (step_random_float(e) < 0.08f) {

        e->cadence_target = step_random_range(
            e, 0.34f, 0.62f
        );
    }

    e->cadence +=
        (e->cadence_target - e->cadence) * 0.20f;

    float interval = (
        e->cadence +
        step_random_range(e, -0.065f, 0.075f)
    ) * WALK_SPEED;

    interval = step_clampf(interval, 0.27f, 2.5f);

    if (step_random_float(e) < 0.045f) {

        interval +=
            step_random_range(e, 0.30f, 0.95f) * WALK_SPEED;
    }

    return (int)(interval * STEP_SAMPLE_RATE);
}


/* Soundscape water engine: original synthesis code follows. */

/*
 * SDL2 audio output.
 *
 * Each synthesis thread owns one SDL audio device and queues PCM data to it.
 * This preserves the original architecture where each engine had its own
 * PulseAudio playback stream; the OS/audio backend mixes the resulting
 * streams to the physical output device.
 */
static SDL_AudioDeviceID pulse_open_playback(SDL_AudioFormat format,
                                               uint8_t channels,
                                               uint32_t rate,
                                               const char *stream_name) {
  SDL_AudioSpec desired;
  SDL_zero(desired);
  desired.freq = (int)rate;
  desired.format = format;
  desired.channels = channels;
  desired.samples = 1024;
  desired.callback = NULL; /* SDL_QueueAudio mode */

  SDL_AudioDeviceID device = SDL_OpenAudioDevice(
      NULL, 0, &desired, NULL, 0);

  if (device == 0) {
    fprintf(stderr, "SDL2: cannot open '%s': %s\n",
            stream_name, SDL_GetError());
    return 0;
  }

  SDL_PauseAudioDevice(device, 0);
  return device;
}

static int pulse_write(SDL_AudioDeviceID device, const void *data, size_t bytes,
                       const char *stream_name) {
  if (device == 0)
    return -1;

  /*
   * SDL_QueueAudio is non-blocking.  Apply back-pressure so the synthesis
   * thread behaves similarly to pa_simple_write instead of growing the SDL
   * queue without bound.
   */
  const Uint32 max_queued = (Uint32)(bytes * 4u);
  while (SDL_GetQueuedAudioSize(device) > max_queued) {
    SDL_Delay(1);
  }

  if (SDL_QueueAudio(device, data, (Uint32)bytes) < 0) {
    fprintf(stderr, "SDL2: queue failed for '%s': %s\n",
            stream_name, SDL_GetError());
    return -1;
  }
  return 0;
}

static void pulse_close(SDL_AudioDeviceID *device) {
  if (device && *device) {
    SDL_ClearQueuedAudio(*device);
    SDL_CloseAudioDevice(*device);
    *device = 0;
  }
}

#define SPH_WINDOW_SIZE 5
#define METALLIC_FIX_STAGES 4
#define BUFFER_LEN 1024
#define TWO_PI 6.283185307179586
#define MAX_BUBBLES 128
#define PI 3.14159265358979323846
#define GRID_SIZE 32
#define MAX_POLYPHONY 4
#define SLOW_LFO_SPEED 0.0012f
#define SAMPLE_RATE 44100
#define BUFFER_FRAMES 4096
#define NUM_DROPLETS 128
#define REVERB_DELAY_SAMPLES 6000
#define SAMPLE_RATE 44100
#define STREAM_BUFFER_SIZE 2048
static int blur_initializedx = 0;
#define MESH_ROWS 32
#define MESH_COLS 32
#define VOLUME_SCALE 5.00f
#define BUFFER_SIZE 512
#define SAMPLE_RATE 44100
#define CHANNELS 2
#define BUFFER_SIZEX 512
#define BUFFER_SIZEXZ 512
#define MAX_BUBBLES 128
#define MAX_BUBBLESZ 128
static const float C_SPEED = 0.15f;
static const float DAMPING = 0.992f;
static float grid1[GRID_SIZE][GRID_SIZE];
static float grid2[GRID_SIZE][GRID_SIZE];
static float (*current_grid)[GRID_SIZE] = NULL;
static float (*previous_grid)[GRID_SIZE] = NULL;
#define STAGE1_L 149
#define STAGE1_R 173
#define STAGE2_L 331
#define STAGE2_R 379
#define STAGE3_L 563
#define STAGE3_R 617
#define STAGE4_L 827
#define STAGE4_R 911
static float buf_1l[STAGE1_L], buf_1r[STAGE1_R];
static float buf_2l[STAGE2_L], buf_2r[STAGE2_R];
static float buf_3l[STAGE3_L], buf_3r[STAGE3_R];
static float buf_4l[STAGE4_L], buf_4r[STAGE4_R];
static int idx_1l = 0, idx_1r = 0;
static int idx_2l = 0, idx_2r = 0;
static int idx_3l = 0, idx_3r = 0;
static int idx_4l = 0, idx_4r = 0;
static const float FLUID_SPEEDZ = 15.0f;
typedef struct {
  int active;
  float phase;
  float amp;
  float decay;
  float pan;
  float base_radius;
  float age;
} CrystalBubblez;
static CrystalBubblez pools[MAX_BUBBLES];
static int active_indices[MAX_BUBBLES];
static int active_count = 0;
float minnaert_freqz(float r) {
  if (r < 0.0001f)
    return 20000.0f;
  return 3.0f / r;
}
void trigger_crystalx(float energy, float pan) {
  if (active_count >= MAX_BUBBLES)
    return;
  for (int i = 0; i < MAX_BUBBLES; i++) {
    if (!pools[i].active) {
      pools[i].active = 1;
      pools[i].phase = 0.0f;
      pools[i].age = 0.0f;
      pools[i].pan = pan;
      float r0 = 0.0006f + (((float)rand() / (float)RAND_MAX) * 0.015f);
      pools[i].base_radius =
          0.0002f + (((float)rand() / (float)RAND_MAX) * 0.0038f);
      pools[i].amp = energy * 0.06f;
      pools[i].decay = 25.0f + (((float)rand() / (float)RAND_MAX) * 40.0f);
      active_indices[active_count] = i;
      active_count++;
      break;
    }
  }
}
void apply_extreme_water_blur(float *l, float *r) {
  float k = 0.61f;
  float in_l = *l;
  float in_r = *r;
  float out, old;
  old = buf_1l[idx_1l];
  out = -k * in_l + old;
  buf_1l[idx_1l] = in_l + k * out;
  idx_1l = (idx_1l + 1) % STAGE1_L;
  in_l = out;
  old = buf_2l[idx_2l];
  out = -k * in_l + old;
  buf_2l[idx_2l] = in_l + k * out;
  idx_2l = (idx_2l + 1) % STAGE2_L;
  in_l = out;
  old = buf_3l[idx_3l];
  out = -k * in_l + old;
  buf_3l[idx_3l] = in_l + k * out;
  idx_3l = (idx_3l + 1) % STAGE3_L;
  in_l = out;
  old = buf_4l[idx_4l];
  out = -k * in_l + old;
  buf_4l[idx_4l] = in_l + k * out;
  idx_4l = (idx_4l + 1) % STAGE4_L;
  *l = out;
  old = buf_1r[idx_1r];
  out = -k * in_r + old;
  buf_1r[idx_1r] = in_r + k * out;
  idx_1r = (idx_1r + 1) % STAGE1_R;
  in_r = out;
  old = buf_2r[idx_2r];
  out = -k * in_r + old;
  buf_2r[idx_2r] = in_r + k * out;
  idx_2r = (idx_2r + 1) % STAGE2_R;
  in_r = out;
  old = buf_3r[idx_3r];
  out = -k * in_r + old;
  buf_3r[idx_3r] = in_r + k * out;
  idx_3r = (idx_3r + 1) % STAGE3_R;
  in_r = out;
  old = buf_4r[idx_4r];
  out = -k * in_r + old;
  buf_4r[idx_4r] = in_r + k * out;
  idx_4r = (idx_4r + 1) % STAGE4_R;
  *r = out;
}
void render_samplesz(float *l, float *r) {
  *l = 0.0f;
  *r = 0.0f;
  for (int a = 0; a < active_count; a++) {
    int i = active_indices[a];
    pools[i].age += (1.0f / (float)SAMPLE_RATE) * FLUID_SPEEDZ;
    float current_radius = pools[i].base_radius - (pools[i].age * 0.0085f);
    float current_freq = minnaert_freqz(current_radius);
    pools[i].amp *= expf(-pools[i].decay * (1.0f / (float)SAMPLE_RATE));
    if (pools[i].amp < 0.0001f || current_freq > 19000.0f ||
        current_radius <= 0.0001f) {
      pools[i].active = 0;
      active_indices[a] = active_indices[active_count - 1];
      active_count--;
      a--;
      continue;
    }
    float delta = (2.0f * M_PI * current_freq) / (float)SAMPLE_RATE;
    pools[i].phase += delta;
    if (pools[i].phase > 2.0f * M_PI)
      pools[i].phase -= 2.0f * M_PI;
    float sample = sinf(pools[i].phase) * pools[i].amp;
    if (current_freq > 17500.0f) {
      float click_fade = (19000.0f - current_freq) / 1500.0f;
      sample *= (click_fade < 0.0f ? 0.0f : click_fade);
    }
    *l += sample * (1.0f - pools[i].pan);
    *r += sample * pools[i].pan;
  }
  if (active_count > 1) {
    float dynamic_scaler = 1.8f / sqrtf((float)active_count);
    if (dynamic_scaler < 1.0f) {
      *l *= dynamic_scaler;
      *r *= dynamic_scaler;
    }
  }
  *l *= 0.5f;
  *r *= 0.5f;
  *l = tanhf(*l);
  *r = tanhf(*r);
}
static const int BLUR_DELAYS[METALLIC_FIX_STAGES] = {1433, 1973, 2657, 3529};
typedef struct {
  float *buffer;
  int size;
  int idx;
  float lpf_state;
} OrganicBlurStage;
static OrganicBlurStage blur_L[METALLIC_FIX_STAGES];
static OrganicBlurStage blur_R[METALLIC_FIX_STAGES];
static float x1_L = 0.0f, x2_L = 0.0f, y1_L = 0.0f, y2_L = 0.0f;
static float x1_R = 0.0f, x2_R = 0.0f, y1_R = 0.0f, y2_R = 0.0f;
static int blur_initialized = 0;
void init_organic_blur_static_safe(void) {
  if (blur_initialized)
    return;
  for (int i = 0; i < METALLIC_FIX_STAGES; i++) {
    blur_L[i].size = BLUR_DELAYS[i];
    blur_L[i].buffer = (float *)malloc(BLUR_DELAYS[i] * sizeof(float));
    blur_R[i].size = BLUR_DELAYS[i];
    blur_R[i].buffer = (float *)malloc(BLUR_DELAYS[i] * sizeof(float));
    if (blur_L[i].buffer && blur_R[i].buffer) {
      memset(blur_L[i].buffer, 0, BLUR_DELAYS[i] * sizeof(float));
      memset(blur_R[i].buffer, 0, BLUR_DELAYS[i] * sizeof(float));
    }
    blur_L[i].idx = 0;
    blur_L[i].lpf_state = 0.0f;
    blur_R[i].idx = 0;
    blur_R[i].lpf_state = 0.0f;
  }
  x1_L = x2_L = y1_L = y2_L = 0.0f;
  x1_R = x2_R = y1_R = y2_R = 0.0f;
  blur_initialized = 1;
}
float process_organic_sample(float input, OrganicBlurStage *stages) {
  float sample = input;
  const float diffusion = 0.15f;
  const float damping = 0.25f;
  for (int i = 0; i < METALLIC_FIX_STAGES; i++) {
    if (!stages[i].buffer)
      return input;
    int idx = stages[i].idx;
    int size = stages[i].size;
    float delayed = stages[i].buffer[idx];
    stages[i].lpf_state += damping * (delayed - stages[i].lpf_state);
    delayed = stages[i].lpf_state;
    float output = -diffusion * sample + delayed;
    stages[i].buffer[idx] = sample + diffusion * delayed;
    stages[i].idx = (idx + 1) % size;
    sample = output;
  }
  return sample;
}
void blur_bubbles_engine(int16_t *buffer, int frames) {
  if (!blur_initialized) {
    init_organic_blur_static_safe();
  }
  const float ocean_wash_blend = 0.5f;
  const float stream_gain_limit = 5.0f;
  const float b0 = 0.046f, b1 = 0.0f, b2 = -0.046f;
  const float a1 = -1.890f, a2 = 0.907f;
  for (int f = 0; f < frames; f++) {
    float left_in = (float)buffer[f * 2];
    float right_in = (float)buffer[f * 2 + 1];
    float wet_l = process_organic_sample(left_in, blur_L);
    float wet_r = process_organic_sample(right_in, blur_R);
    float raw_mix_L =
        (left_in * (1.0f - ocean_wash_blend)) + (wet_l * ocean_wash_blend);
    float raw_mix_R =
        (right_in * (1.0f - ocean_wash_blend)) + (wet_r * ocean_wash_blend);
    float brook_L =
        b0 * raw_mix_L + b1 * x1_L + b2 * x2_L - a1 * y1_L - a2 * y2_L;
    x2_L = x1_L;
    x1_L = raw_mix_L;
    y2_L = y1_L;
    y1_L = brook_L;
    float brook_R =
        b0 * raw_mix_R + b1 * x1_R + b2 * x2_R - a1 * y1_R - a2 * y2_R;
    x2_R = x1_R;
    x1_R = raw_mix_R;
    y2_R = y1_R;
    y1_R = brook_R;
    float out_l = brook_L * stream_gain_limit;
    float out_r = brook_R * stream_gain_limit;
    if (out_l > 32767.0f)
      out_l = 32767.0f;
    if (out_l < -32768.0f)
      out_l = -32768.0f;
    if (out_r > 32767.0f)
      out_r = 32767.0f;
    if (out_r < -32768.0f)
      out_r = -32768.0f;
    buffer[f * 2] = (int16_t)out_l;
    buffer[f * 2 + 1] = (int16_t)out_r;
  }
}
static const float FLUID_SPEED = 1.0f;
static const float BUBBLE_SIZE_MIN = 0.001f;
static const float BUBBLE_SIZE_MAX = 0.029f;
typedef struct {
  int active;
  float phase, amp, decay, pan, base_radius, age;
} CrystalBubble;
static CrystalBubble pool[MAX_BUBBLES];
float minnaert_freq(float r) {
  if (r <= 0.00001f)
    return 20000.0f;
  return (1.0f / (2.0f * (float)M_PI * r)) *
         sqrtf((3.0f * 1.4f * 101325.0f) / 1000.0f);
}
void trigger_crystal(float energy, float pan) {
  for (int i = 0; i < MAX_BUBBLES; i++) {
    if (!pool[i].active) {
      pool[i].active = 1;
      pool[i].phase = 0.0f;
      pool[i].pan = pan;
      pool[i].age = 0.0f;
      float size_range = BUBBLE_SIZE_MAX - BUBBLE_SIZE_MIN;
      pool[i].base_radius = BUBBLE_SIZE_MIN + ((1.0f - energy) * size_range);
      pool[i].amp = 0.20f * energy;
      pool[i].decay = 0.995f;
      break;
    }
  }
}
void render_samples(float *l, float *r) {
  *l = 0.0f;
  *r = 0.0f;
  float dt = 1.0f / SAMPLE_RATE;
  for (int i = 0; i < MAX_BUBBLES; i++) {
    if (pool[i].active) {
      float current_radius =
          pool[i].base_radius *
          (1.0f - 0.12f * logf(1.0f + (pool[i].age * FLUID_SPEED) * 40.0f));
      float current_freq = minnaert_freq(current_radius);
      float s = sinf(pool[i].phase) * pool[i].amp;
      *l += s * (1.0f - pool[i].pan);
      *r += s * pool[i].pan;
      pool[i].phase += 2.0f * (float)M_PI * current_freq * dt;
      pool[i].amp *= pool[i].decay;
      pool[i].age += dt;
      if (pool[i].amp < 0.0001f || current_freq > 19500.0f) {
        pool[i].active = 0;
      }
    }
  }
  if (*l > 0.95f)
    *l = 0.95f;
  else if (*l < -0.95f)
    *l = -0.95f;
  if (*r > 0.95f)
    *r = 0.95f;
  else if (*r < -0.95f)
    *r = -0.95f;
}
typedef struct {
  int keep_running;
} EngineControl;
/*unsigned int xor_seed = 8675309U;
inline float fast_white_noise() {
  xor_seed ^= xor_seed << 13;
  xor_seed ^= xor_seed >> 17;
  xor_seed ^= xor_seed << 5;
  return ((float)xor_seed / (float)4294967295U) * 2.0f - 1.0f;
}*/
static unsigned int xor_seed = 8675309U;

static inline float fast_white_noise(void)
{
    xor_seed ^= xor_seed << 13;
    xor_seed ^= xor_seed >> 17;
    xor_seed ^= xor_seed << 5;

    return ((float)xor_seed / 4294967295.0f) * 2.0f - 1.0f;
}


static void *run_waveguide_mesh_engine(void *arg) {
  EngineControl *ctrl = (EngineControl *)arg;
  SDL_AudioDeviceID handle = pulse_open_playback(
      AUDIO_S16LSB, 1, SAMPLE_RATE, "waveguide mesh");
  const size_t frames = STREAM_BUFFER_SIZE;
  short audio_buffer[STREAM_BUFFER_SIZE];

  if (!handle) {
    ctrl->keep_running = 0;
    return NULL;
  }

  float mesh_pos[MESH_ROWS][MESH_COLS] = {{0.0f}};
  float mesh_vel[MESH_ROWS][MESH_COLS] = {{0.0f}};
  float low_pass_blur = 0.0f;
  const float blur_alpha = 0.05f;

  while (ctrl->keep_running) {
    for (int i = 0; i < STREAM_BUFFER_SIZE; i++) {
      mesh_pos[MESH_ROWS / 2][MESH_COLS / 2] +=
          fast_white_noise() * 0.12f;

      const float wave_speed_sq = 0.22f;
      const float viscosity_friction = 0.985f;

      for (int r = 1; r < MESH_ROWS - 1; r++) {
        for (int c = 1; c < MESH_COLS - 1; c++) {
          float spatial_acceleration =
              (mesh_pos[r + 1][c] + mesh_pos[r - 1][c] +
               mesh_pos[r][c + 1] + mesh_pos[r][c - 1] -
               4.0f * mesh_pos[r][c]);
          float acceleration = spatial_acceleration * wave_speed_sq;
          mesh_vel[r][c] =
              (mesh_vel[r][c] + acceleration) * viscosity_friction;
        }
      }

      for (int r = 1; r < MESH_ROWS - 1; r++) {
        for (int c = 1; c < MESH_COLS - 1; c++) {
          mesh_pos[r][c] += mesh_vel[r][c];
        }
      }

      float mesh_output_mix =
          mesh_pos[MESH_ROWS / 4][MESH_COLS / 4] +
          mesh_pos[3 * MESH_ROWS / 4][3 * MESH_COLS / 4] +
          mesh_pos[MESH_ROWS / 2][MESH_COLS / 3];

      low_pass_blur =
          (blur_alpha * mesh_output_mix) +
          ((1.0f - blur_alpha) * low_pass_blur);

      float final_signal = low_pass_blur * 0.15f * VOLUME_SCALE;
      if (final_signal > 1.0f)
        final_signal = 1.0f;
      if (final_signal < -1.0f)
        final_signal = -1.0f;

      audio_buffer[i] = (short)(final_signal * 30000.0f);
    }

    if (pulse_write(handle, audio_buffer,
                    (size_t)frames * sizeof(audio_buffer[0]),
                    "waveguide mesh") < 0) {
      ctrl->keep_running = 0;
      break;
    }
  }

  pulse_close(&handle);
  return NULL;
}
void play_waveguide_mesh_sound() {
  pthread_t thread;
  EngineControl ctrl = {.keep_running = 1};
  printf("Streaming via SDL2... Press [ENTER] to stop.\n\n");
  if (pthread_create(&thread, NULL, run_waveguide_mesh_engine, &ctrl) != 0) {
    fprintf(stderr, "Thread initialization error.\n");
    return;
  }
  getchar();
  exit(1);
  ctrl.keep_running = 0;
  pthread_join(thread, NULL);
  printf("Sound mesh engine cleanly shut down.\n");
}
float sph_cubic_spline_kernel(float distance, float h) {
  float q = fabsf(distance) / h;
  if (q >= 1.0f)
    return 0.0f;
  float sigma = 2.0f / (3.0f * h);
  if (q < 0.5f) {
    return sigma * (1.0f - 6.0f * q * q + 6.0f * q * q * q);
  } else {
    return sigma * (2.0f * powf(1.0f - q, 3.0f));
  }
}
void smooth_bubbles_sph(int16_t *buffer, int frames, float smoothing_radius) {
  int total_samples = frames * 2;
  float *temp_buffer = (float *)malloc(total_samples * sizeof(float));
  if (temp_buffer == NULL)
    return;
  for (int i = 0; i < total_samples; i++) {
    temp_buffer[i] = (float)buffer[i];
  }
  for (int ch = 0; ch < 2; ch++) {
    for (int f = 0; f < frames; f++) {
      int current_idx = f * 2 + ch;
      float weighted_sum = 0.0f;
      float total_weight = 0.0f;
      for (int neighbor = -SPH_WINDOW_SIZE; neighbor <= SPH_WINDOW_SIZE;
           neighbor++) {
        int target_frame = f + neighbor;
        if (target_frame >= 0 && target_frame < frames) {
          int neighbor_idx = target_frame * 2 + ch;
          float distance = (float)neighbor;
          float weight = sph_cubic_spline_kernel(distance, smoothing_radius);
          weighted_sum += temp_buffer[neighbor_idx] * weight;
          total_weight += weight;
        }
      }
      if (total_weight > 0.0001f) {
        float smoothed_sample = weighted_sum / total_weight;
        float dither = (((float)rand() / (float)RAND_MAX) - 0.5f);
        smoothed_sample += dither;
        if (smoothed_sample > 32767.0f)
          smoothed_sample = 32767.0f;
        if (smoothed_sample < -32768.0f)
          smoothed_sample = -32768.0f;
        buffer[current_idx] = (int16_t)smoothed_sample;
      }
    }
  }
  free(temp_buffer);
}
double carrier_phase_left = 0.0;
double carrier_phase_right = 0.0;
double carrier_freq_left = 40.0;
double carrier_freq_right = 42.5;
double binaural_volume = 0.05;
const float MASTER_VOLUME_GAIN = 4.0f;
const float BASTON_WEIGHT = 0.60f;
const float SCHOLASTIC_WEIGHT = 0.40f;
typedef struct {
  float age;
  float duration;
  float base_freq;
  float amp_envelope;
  int active;
} DropletVoice;
static DropletVoice drops_L[MAX_POLYPHONY];
static DropletVoice drops_R[MAX_POLYPHONY];
static uint32_t noise_state = 123456789;
static double total_elapsed_time = 0.0;
static float current_grid_density = 0.0001f;
float reverb_buffer_l[REVERB_DELAY_SAMPLES] = {0.0f};
float reverb_buffer_r[REVERB_DELAY_SAMPLES] = {0.0f};
int reverb_idx = 0;
const float feedback = 0.1f;
const float dry_mix = 0.65f;
const float wet_mix = 0.45f;
const double MASTER_VOLUME = 25;
double BUBBLE_RATE_HZ = 1.0;
double DROPLET_SIZE_MIN = 0.000005;
double DROPLET_SIZE_MAX = 0.00025;
typedef struct {
  int active;
  double current_phase;
  double age;
  double duration;
  double amplitude;
  double sweep_start;
  double sweep_end;
  double sweep_range;
  double sweep_factor;
  double pan_left;
  double pan_right;
} Droplet;
Droplet droplets[NUM_DROPLETS];
double rand_double(double min, double max) {
  return min + ((double)rand() / (double)RAND_MAX) * (max - min);
}
void trigger_droplet() {
  for (int i = 0; i < NUM_DROPLETS; i++) {
    if (!droplets[i].active) {
      droplets[i].active = 1;
      droplets[i].current_phase = 0.0;
      droplets[i].age = 0.0;
      double size_range = DROPLET_SIZE_MAX - DROPLET_SIZE_MIN;
      double randomized_radius =
          DROPLET_SIZE_MIN + (((double)rand() / RAND_MAX) * size_range);
      double size_factor = DROPLET_SIZE_MIN / randomized_radius;
      double micro_drift = (((double)rand() / RAND_MAX) - 0.5) * 40.0;
      droplets[i].duration = rand_double(0.06, 0.1);
      droplets[i].amplitude =
          rand_double(0.3, 0.7) * (1.0 / (double)NUM_DROPLETS);
      droplets[i].sweep_start =
          rand_double(50.0, 300.0) * size_factor + micro_drift;
      droplets[i].sweep_end =
          droplets[i].sweep_start + rand_double(2000, 16500.0) * size_factor;
      droplets[i].sweep_range = droplets[i].sweep_end - droplets[i].sweep_start;
      double pan = rand_double(0.0, 1.0);
      droplets[i].pan_left = sqrt(1.0 - pan);
      droplets[i].pan_right = sqrt(pan);
      break;
    }
  }
}
typedef struct {
  int active;
  float frequency;
  float phase;
  float amplitude;
  float decay;
  float pan;
} Bubblezzz;
static Bubblezzz bubble_poolz[MAX_BUBBLES];
void init_gridzzz(void) {
  for (int i = 0; i < GRID_SIZE; i++) {
    for (int j = 0; j < GRID_SIZE; j++) {
      grid1[i][j] = 0.0f;
      grid2[i][j] = 0.0f;
    }
  }
  current_grid = &grid1;
  previous_grid = &grid2;
  for (int i = 0; i < MAX_BUBBLES; i++) {
    bubble_poolz[i].active = 0;
  }
}
void trigger_minnaert_bubblezzz(float grid_energy, int x, int y) {
  for (int i = 0; i < MAX_BUBBLES; i++) {
    if (!bubble_poolz[i].active) {
      float radius = 0.0005f + ((1.0f - grid_energy) * 0.003f);
      bubble_poolz[i].active = 1;
      bubble_poolz[i].frequency = 3.26f / radius;
      bubble_poolz[i].phase = 0.0f;
      bubble_poolz[i].amplitude = grid_energy * 0.15f;
      bubble_poolz[i].decay =
          expf(-0.04f * bubble_poolz[i].frequency / SAMPLE_RATE);
      bubble_poolz[i].pan = (float)x / (float)GRID_SIZE;
      break;
    }
  }
}
void render_next_samplezzz(float *out_left, float *out_right) {
  if ((rand() % 1000) < 15) {
    int cx = 5 + rand() % (GRID_SIZE - 10);
    int cy = 5 + rand() % (GRID_SIZE - 10);
    current_grid[cx][cy] += 0.4f + ((float)rand() / (float)RAND_MAX) * 0.6f;
  }
  for (int i = 1; i < GRID_SIZE - 1; i++) {
    for (int j = 1; j < GRID_SIZE - 1; j++) {
      float neighbors = previous_grid[i - 1][j] + previous_grid[i + 1][j] +
                        previous_grid[i][j - 1] + previous_grid[i][j + 1];
      float next_val = (neighbors * C_SPEED) +
                       (previous_grid[i][j] * (2.0f - 4.0f * C_SPEED)) -
                       current_grid[i][j];
      next_val *= DAMPING;
      float velocity = fabsf(next_val - current_grid[i][j]);
      if (velocity > 0.15f && (rand() % 100) < 5) {
        trigger_minnaert_bubblezzz(velocity > 1.0f ? 1.0f : velocity, i, j);
      }
      current_grid[i][j] = next_val;
    }
  }
  float (*tmp)[GRID_SIZE] = current_grid;
  current_grid = previous_grid;
  previous_grid = tmp;
  *out_left = 0.0f;
  *out_right = 0.0f;
  for (int i = 0; i < MAX_BUBBLES; i++) {
    if (bubble_poolz[i].active) {
      float wave = sinf(bubble_poolz[i].phase) * bubble_poolz[i].amplitude;
      *out_left += wave * (1.0f - bubble_poolz[i].pan);
      *out_right += wave * bubble_poolz[i].pan;
      bubble_poolz[i].phase +=
          2.0f * (float)M_PI * bubble_poolz[i].frequency / SAMPLE_RATE;
      bubble_poolz[i].amplitude *= bubble_poolz[i].decay;
      if (bubble_poolz[i].amplitude < 0.001f)
        bubble_poolz[i].active = 0;
    }
  }
}
void run_soundscape_enginezzz(SDL_AudioDeviceID pcm_handle, float volume) {
  short buffer[BUFFER_SIZE * CHANNELS];
  printf("");
  while (1) {
    for (int i = 0; i < BUFFER_SIZE; i++) {
      float sample_l = 0.0f;
      float sample_r = 0.0f;
      render_next_samplezzz(&sample_l, &sample_r);
      sample_l *= volume;
      sample_r *= volume;
      if (sample_l > 1.0f)
        sample_l = 1.0f;
      if (sample_l < -1.0f)
        sample_l = -1.0f;
      if (sample_r > 1.0f)
        sample_r = 1.0f;
      if (sample_r < -1.0f)
        sample_r = -1.0f;
      buffer[i * 2] = (short)(sample_l * 32767.0f);
      buffer[i * 2 + 1] = (short)(sample_r * 32767.0f);
    }
    if (pulse_write(pcm_handle, buffer, sizeof(buffer),
                    "soundscape engine mono") < 0)
      break;
  }
}
#define SAMPLE_RATE 44100
#define PERIOD_SIZE 512
#define MAX_ACTIVE_BUBBLES 256
#include <math.h>
#include <stdlib.h>
#define SPH_AUDIO_PARTICLES 32
#define SPH_AUDIO_H 0.35f
#define SPH_AUDIO_RHO0 800.0f
#define SPH_AUDIO_K 1200.0f
#define SPH_AUDIO_DT 0.0002f
float s_pos[SPH_AUDIO_PARTICLES];
float s_vel[SPH_AUDIO_PARTICLES];
float s_rho[SPH_AUDIO_PARTICLES];
float s_pres[SPH_AUDIO_PARTICLES];
float s_mass = 1.0f;
float s_phase[SPH_AUDIO_PARTICLES];
float s_fixed_freq[SPH_AUDIO_PARTICLES];
float s_amp[SPH_AUDIO_PARTICLES];
float s_decay_rate[SPH_AUDIO_PARTICLES];
int s_audio_initialized = 0;
void init_sph_audio_engine() {
  for (int i = 0; i < SPH_AUDIO_PARTICLES; i++) {
    s_pos[i] = ((float)rand() / RAND_MAX) * 2.0f;
    s_vel[i] = (((float)rand() / RAND_MAX) * 2.0f - 1.0f) * 0.5f;
    s_rho[i] = SPH_AUDIO_RHO0;
    s_pres[i] = 0.0f;
    s_phase[i] = 0.0f;
    s_fixed_freq[i] = 200.0f;
    s_amp[i] = 0.0f;
    s_decay_rate[i] = 0.995f;
  }
  s_audio_initialized = 1;
}
void render_sph_smooth_to_buffer(float *buffer, unsigned int num_samples,
                                 float master_volume, float external_energy) {
  if (!s_audio_initialized) {
    init_sph_audio_engine();
  }
  float sample_rate = 44100.0f;
  float inv_sample_rate = 1.0f / sample_rate;
  for (unsigned int s = 0; s < num_samples; s++) {
    if (s % 32 == 0) {
      for (int i = 0; i < SPH_AUDIO_PARTICLES; i++) {
        float density_sum = 0.0f;
        for (int j = 0; j < SPH_AUDIO_PARTICLES; j++) {
          float dist = fabsf(s_pos[i] - s_pos[j]);
          if (dist < SPH_AUDIO_H) {
            float q = dist / SPH_AUDIO_H;
            density_sum += s_mass * (2.0f / (3.0f * SPH_AUDIO_H)) *
                           (1.0f - 1.5f * q * q + 0.75f * q * q * q);
          }
        }
        s_rho[i] = (density_sum < 10.0f)
                       ? 10.0f
                       : (density_sum > 1200.0f ? 1200.0f : density_sum);
        s_pres[i] = SPH_AUDIO_K * (s_rho[i] - SPH_AUDIO_RHO0);
      }
      for (int i = 0; i < SPH_AUDIO_PARTICLES; i++) {
        float pressure_force = 0.0f;
        for (int j = 0; j < SPH_AUDIO_PARTICLES; j++) {
          if (i == j)
            continue;
          float dist = s_pos[i] - s_pos[j];
          if (fabsf(dist) < SPH_AUDIO_H && fabsf(dist) > 1e-5f) {
            float sign = (dist > 0.0f) ? 1.0f : -1.0f;
            float grad_w =
                sign * (-12.0f / (SPH_AUDIO_H * SPH_AUDIO_H * SPH_AUDIO_H)) *
                powf(SPH_AUDIO_H - fabsf(dist), 2.0f);
            pressure_force -= s_mass *
                              ((s_pres[i] / (s_rho[i] * s_rho[i])) +
                               (s_pres[j] / (s_rho[j] * s_rho[j]))) *
                              grad_w;
          }
        }
        float random_excitation =
            (((float)rand() / RAND_MAX) * 2.0f - 1.0f) * external_energy * 2.5f;
        float accel = (pressure_force / s_rho[i]) + random_excitation;
        s_vel[i] += accel * SPH_AUDIO_DT;
        s_vel[i] *= 0.90f;
        s_pos[i] += s_vel[i] * SPH_AUDIO_DT;
        int hit_boundary = 0;
        if (s_pos[i] < 0.0f) {
          s_pos[i] = 0.0f;
          s_vel[i] *= -0.1f;
          hit_boundary = 1;
        }
        if (s_pos[i] > 2.0f) {
          s_pos[i] = 2.0f;
          s_vel[i] *= -0.1f;
          hit_boundary = 1;
        }
        float speed = fabsf(s_vel[i]);
        if ((hit_boundary || speed > 1.4f) && (s_amp[i] <= 0.00001f) &&
            (rand() % 100 < 4)) {
          float density_ratio = s_rho[i] / SPH_AUDIO_RHO0;
          s_fixed_freq[i] = 120.0f + (150.0f * density_ratio) +
                            (((float)rand() / RAND_MAX) * 50.0f);
          if (s_fixed_freq[i] > 380.0f)
            s_fixed_freq[i] = 380.0f;
          if (s_fixed_freq[i] < 100.0f)
            s_fixed_freq[i] = 100.0f;
          s_amp[i] = 0.004f * master_volume;
          s_phase[i] = 0.0f;
          s_decay_rate[i] = 0.994f;
        }
      }
    }
    float mixed_sample = 0.0f;
    for (int i = 0; i < SPH_AUDIO_PARTICLES; i++) {
      if (s_amp[i] > 0.00001f) {
        s_phase[i] += 2.0f * M_PI * s_fixed_freq[i] * inv_sample_rate;
        if (s_phase[i] >= 2.0f * M_PI)
          s_phase[i] -= 2.0f * M_PI;
        mixed_sample += sinf(s_phase[i]) * s_amp[i];
        s_amp[i] *= s_decay_rate[i];
      }
    }
    float final_out = buffer[s] + mixed_sample;
    if (final_out > 0.95f)
      final_out = 0.95f;
    if (final_out < -0.95f)
      final_out = -0.95f;
    buffer[s] = final_out;
  }
}
#include <string.h>
#define SHARED_SPACE_SIZE 8192
#define SHARED_SPACE_MASK (SHARED_SPACE_SIZE - 1)
typedef struct {
  float acoustic_pressure[SHARED_SPACE_SIZE];
  int write_pos;
} FluidAcousticMedium;
static FluidAcousticMedium global_water_pool = {{0.0f}, 0};
void apply_cross_splash_ripples(float *buffer, int num_samples) {
  static int pool_ready = 0;
  if (!pool_ready) {
    memset(global_water_pool.acoustic_pressure, 0,
           sizeof(global_water_pool.acoustic_pressure));
    global_water_pool.write_pos = 0;
    pool_ready = 1;
  }
  static const int nodes[3] = {431, 1013, 2129};
  static const float coupling_gains[3] = {0.18f, 0.12f, 0.06f};
  for (int i = 0; i < num_samples; i++) {
    float dry_input = buffer[i];
    float environmental_energy = 0.0f;
    for (int n = 0; n < 3; n++) {
      int read_pos =
          (global_water_pool.write_pos - nodes[n]) & SHARED_SPACE_MASK;
      environmental_energy +=
          global_water_pool.acoustic_pressure[read_pos] * coupling_gains[n];
    }
    static float lp_state = 0.0f;
    float alpha = 0.22f;
    lp_state = (alpha * environmental_energy) + ((1.0f - alpha) * lp_state);
    float wave_collision = sinf(dry_input * 1.5f + lp_state * 0.45f) * 0.60f;
    float mix_node = (dry_input * 0.25f) + (lp_state * 0.10f);
    if (mix_node > -1e-15f && mix_node < 1e-15f)
      mix_node = 0.0f;
    global_water_pool.acoustic_pressure[global_water_pool.write_pos] = mix_node;
    global_water_pool.write_pos =
        (global_water_pool.write_pos + 1) & SHARED_SPACE_MASK;
    buffer[i] = dry_input + (wave_collision * 0.30f);
  }
}
#define GRID_N 32
#define GRID_SIZE ((GRID_N + 2) * (GRID_N + 2))
#define IX(i, j) ((i) + (GRID_N + 2) * (j))
static float fluid_u[GRID_SIZE];
static float fluid_v[GRID_SIZE];
static float fluid_u_prev[GRID_SIZE];
static float fluid_v_prev[GRID_SIZE];
static float fluid_d[GRID_SIZE];
static float fluid_d_prev[GRID_SIZE];
void set_bnd(int N, int b, float *x) {
  for (int i = 1; i <= N; i++) {
    x[IX(0, i)] = (b == 1) ? -x[IX(1, i)] : x[IX(1, i)];
    x[IX(N + 1, i)] = (b == 1) ? -x[IX(N, i)] : x[IX(N, i)];
    x[IX(i, 0)] = (b == 2) ? -x[IX(i, 1)] : x[IX(i, 1)];
    x[IX(i, N + 1)] = (b == 2) ? -x[IX(i, N)] : x[IX(i, N)];
  }
  x[IX(0, 0)] = 0.5f * (x[IX(1, 0)] + x[IX(0, 1)]);
  x[IX(0, N + 1)] = 0.5f * (x[IX(1, N + 1)] + x[IX(0, N)]);
  x[IX(N + 1, 0)] = 0.5f * (x[IX(N, 0)] + x[IX(N + 1, 1)]);
  x[IX(N + 1, N + 1)] = 0.5f * (x[IX(N, N + 1)] + x[IX(N + 1, N)]);
}
void lin_solve(int N, int b, float *x, float *x0, float a, float c) {
  float cRecip = 1.0f / c;
  for (int k = 0; k < 20; k++) {
    for (int j = 1; j <= N; j++) {
      for (int i = 1; i <= N; i++) {
        x[IX(i, j)] = (x0[IX(i, j)] + a * (x[IX(i + 1, j)] + x[IX(i - 1, j)] +
                                           x[IX(i, j + 1)] + x[IX(i, j - 1)])) *
                      cRecip;
      }
    }
    set_bnd(N, b, x);
  }
}
void add_source(int N, float *x, float *s, float dt) {
  int size = (N + 2) * (N + 2);
  for (int i = 0; i < size; i++) {
    x[i] += dt * s[i];
  }
}
void diffuse(int N, int b, float *x, float *x0, float diff, float dt) {
  float a = dt * diff * N * N;
  lin_solve(N, b, x, x0, a, 1.0f + 4.0f * a);
}
void advect(int N, int b, float *d, float *d0, float *u, float *v, float dt) {
  float dt0 = dt * N;
  for (int j = 1; j <= N; j++) {
    for (int i = 1; i <= N; i++) {
      float x = (float)i - dt0 * u[IX(i, j)];
      float y = (float)j - dt0 * v[IX(i, j)];
      if (x < 0.5f)
        x = 0.5f;
      if (x > (float)N + 0.5f)
        x = (float)N + 0.5f;
      if (y < 0.5f)
        y = 0.5f;
      if (y > (float)N + 0.5f)
        y = (float)N + 0.5f;
      int i0 = (int)x;
      int i1 = i0 + 1;
      int j0 = (int)y;
      int j1 = j0 + 1;
      float s1 = x - (float)i0;
      float s0 = 1.0f - s1;
      float t1 = y - (float)j0;
      float t0 = 1.0f - t1;
      d[IX(i, j)] = s0 * (t0 * d0[IX(i0, j0)] + t1 * d0[IX(i0, j1)]) +
                    s1 * (t0 * d0[IX(i1, j0)] + t1 * d0[IX(i1, j1)]);
    }
  }
  set_bnd(N, b, d);
}
void project(int N, float *u, float *v, float *p, float *div) {
  for (int j = 1; j <= N; j++) {
    for (int i = 1; i <= N; i++) {
      div[IX(i, j)] = -0.5f *
                      (u[IX(i + 1, j)] - u[IX(i - 1, j)] + v[IX(i, j + 1)] -
                       v[IX(i, j - 1)]) /
                      (float)N;
      p[IX(i, j)] = 0.0f;
    }
  }
  set_bnd(N, 0, div);
  set_bnd(N, 0, p);
  lin_solve(N, 0, p, div, 1.0f, 4.0f);
  for (int j = 1; j <= N; j++) {
    for (int i = 1; i <= N; i++) {
      u[IX(i, j)] -= 0.5f * (float)N * (p[IX(i + 1, j)] - p[IX(i - 1, j)]);
      v[IX(i, j)] -= 0.5f * (float)N * (p[IX(i, j + 1)] - p[IX(i, j - 1)]);
    }
  }
  set_bnd(N, 1, u);
  set_bnd(N, 2, v);
}
void vel_step(int N, float *u, float *v, float *u0, float *v0, float visc,
              float dt) {
  add_source(N, u, u0, dt);
  add_source(N, v, v0, dt);
  float *tmp;
  tmp = u;
  u = u0;
  u0 = tmp;
  diffuse(N, 1, u, u0, visc, dt);
  tmp = v;
  v = v0;
  v0 = tmp;
  diffuse(N, 2, v, v0, visc, dt);
  project(N, u, v, u0, v0);
  tmp = u;
  u = u0;
  u0 = tmp;
  tmp = v;
  v = v0;
  v0 = tmp;
  advect(N, 1, u, u0, u0, v0, dt);
  advect(N, 2, v, v0, u0, v0, dt);
  project(N, u, v, u0, v0);
}
void dens_step(int N, float *x, float *x0, float *u, float *v, float diff,
               float dt) {
  add_source(N, x, x0, dt);
  float *tmp = x;
  x = x0;
  x0 = tmp;
  diffuse(N, 0, x, x0, diff, dt);
  tmp = x;
  x = x0;
  x0 = tmp;
  advect(N, 0, x, x0, u, v, dt);
}
typedef struct {
  int active;
  float current_time;
  float minnaert_freq;
  float decay_rate;
  float pitch_drift;
  float amplitude;
  int sample_delay;
} Bubbleyyy;
Bubbleyyy bubble_poolyyy[MAX_ACTIVE_BUBBLES];
float global_time = 0.0f;
float generate_roaring_fluid_noise(float t) {
  float white = ((float)rand() / RAND_MAX) * 2.0f - 1.0f;
  float wave_grid = (sinf(2.0f * M_PI * 7.0f * t) * 0.45f +
                     sinf(2.0f * M_PI * 19.0f * t) * 0.30f +
                     sinf(2.0f * M_PI * 43.0f * t) * 0.15f +
                     sinf(2.0f * M_PI * 110.0f * t) * 0.10f);
  return (wave_grid * 0.7f + white * 0.3f) * 0.12f;
}
void spawn_bounded_bubble(float volume, float speed, float min_radius,
                          float max_radius) {
  for (int i = 0; i < MAX_ACTIVE_BUBBLES; i++) {
    if (!bubble_poolyyy[i].active) {
      const float gamma = 1.4f;
      const float p_A = 101325.0f;
      const float rho = 1000.0f;
      float radius_range = max_radius - min_radius;
      float target_radius =
          min_radius + (((float)rand() / RAND_MAX) * radius_range);
      float speed_compression = 1.0f / (1.0f + (speed * 0.15f));
      float a = target_radius * speed_compression;
      if (a < 0.0001f)
        a = 0.0001f;
      float freq =
          (1.0f / (2.0f * M_PI * a)) * sqrtf((3.0f * gamma * p_A) / rho);
      bubble_poolyyy[i].minnaert_freq =
          freq + (((float)rand() / RAND_MAX) * 200.0f - 150.0f);
      if (bubble_poolyyy[i].minnaert_freq < 150.0f)
        bubble_poolyyy[i].minnaert_freq = 150.0f;
      bubble_poolyyy[i].active = 1;
      bubble_poolyyy[i].current_time = 0.0f;
      float size_factor = a / 0.01f;
      bubble_poolyyy[i].decay_rate =
          (50.0f + ((float)rand() / RAND_MAX) * 150.0f) *
          (1.0f / (size_factor + 0.5f));
      bubble_poolyyy[i].pitch_drift =
          (0.6f + ((float)rand() / RAND_MAX) * 1.2f) *
          (1.0f / (size_factor + 0.2f));
      bubble_poolyyy[i].sample_delay = rand() % PERIOD_SIZE;
      bubble_poolyyy[i].amplitude =
          (volume * 0.02f) * (0.2f + ((float)rand() / RAND_MAX) * 0.5f);
      float calculated_amp =
          (volume * 0.05f) * (0.2f + ((float)rand() / RAND_MAX) * 0.8f);
      if (bubble_poolyyy[i].minnaert_freq < 350.0f) {
        float attenuation = (bubble_poolyyy[i].minnaert_freq - 150.0f) / 200.0f;
        if (attenuation < 0.05f)
          attenuation = 0.05f;
        calculated_amp *= attenuation;
      }
      bubble_poolyyy[i].amplitude = calculated_amp;
      break;
    }
  }
}
void generate_audio_frame(float *buffer, int num_samples, float volume,
                          int num_splashes, float speed, float min_r,
                          float max_r) {
  for (int i = 0; i < num_samples; i++)
    buffer[i] = 0.0f;
  float dt = 1.0f / 44100.0f;
  static float last_bubble_sample[MAX_ACTIVE_BUBBLES] = {0.0f};
  static float last_bubble_sample_2[MAX_ACTIVE_BUBBLES] = {0.0f};
  float spawn_chance = 0.40f; 
  int spawn_count = 3 + (num_splashes / 5);
  for (int b = 0; b < spawn_count; b++) {
    float roll = (float)rand() / (float)RAND_MAX;
    if (roll < spawn_chance) {
      spawn_bounded_bubble(volume, speed, min_r, max_r);
    }
  }
  const float jitter_rate = 2.0f;
  const float jitter_depth = 0.03f;
  for (int b = 0; b < MAX_ACTIVE_BUBBLES; b++) {
    if (!bubble_poolyyy[b].active)
      continue;
    float freq_attenuation = 1.0f;
    if (bubble_poolyyy[b].minnaert_freq > 500.0f) {
      freq_attenuation =
          1.0f - (1.0f * ((bubble_poolyyy[b].minnaert_freq - 500.0f) / 500.0f));
      if (freq_attenuation < 0.0f)
        freq_attenuation = 0.0f;
    }
    for (int i = 0; i < num_samples; i++) {
      float t = bubble_poolyyy[b].current_time;
      float envelope = expf(-bubble_poolyyy[b].decay_rate * t);
      (1.0f + bubble_poolyyy[b].pitch_drift * t);
      float base_freq = bubble_poolyyy[b].minnaert_freq *
                        (1.0f + bubble_poolyyy[b].pitch_drift * t);
      float jitter =
          sinf(2.0f * M_PI * jitter_rate * t + b) * (base_freq * jitter_depth);
      float current_freq = base_freq + jitter;
      float raw_sample = sinf(2.0f * M_PI * current_freq * t) * envelope *
                         (bubble_poolyyy[b].amplitude);
      float alpha = 0.05f;
      float stage1 =
          (alpha * raw_sample) + ((1.0f - alpha) * last_bubble_sample[b]);
      last_bubble_sample[b] = stage1;
      float smudged_sample =
          (alpha * stage1) + ((1.0f - alpha) * last_bubble_sample_2[b]);
      last_bubble_sample_2[b] = smudged_sample;
      float bubble_gain = 5.0f;
      buffer[i] += smudged_sample * bubble_gain;
      bubble_poolyyy[b].current_time += dt;
      if (envelope < 0.001f) {
        bubble_poolyyy[b].active = 0;
        last_bubble_sample[b] = 0.0f;
        last_bubble_sample_2[b] = 0.0f;
      }
    }
  }
  static float last_filter_out = 0.0f;
  float filter_alpha = 0.02f;
  for (int i = 0; i < num_samples; i++) {
    global_time += 1.0f / SAMPLE_RATE;
    float filtered_sample =
        (filter_alpha * buffer[i]) + ((1.0f - filter_alpha) * last_filter_out);
    last_filter_out = filtered_sample;
    buffer[i] = filtered_sample;
    if (buffer[i] > 1.0f)
      buffer[i] = 1.0f;
    else if (buffer[i] < -1.0f)
      buffer[i] = -1.0f;
    else
      buffer[i] = buffer[i] - (1.0f / 3.0f) * powf(buffer[i], 3.0f);
  }
}
void *loop_one(void *arg) {
  (void)arg;
  srand((unsigned int)time(NULL));
  SDL_AudioDeviceID handle = pulse_open_playback(
      AUDIO_F32LSB, 1, SAMPLE_RATE, "fluid loop one");
  float buffer[PERIOD_SIZE];

  for (int i = 0; i < MAX_ACTIVE_BUBBLES; i++)
    bubble_poolyyy[i].active = 0;

  float min_splash_radius = 0.00050f;
  float max_splash_radius = 0.150f;
  float volume_var = 1.0f;
  int number_splashes_var = 5;
  float speed_var = 1.0f;

  if (!handle)
    return NULL;

  int burst_cooldown = 0;
  int frames_since_last_splash = 0;
  int frames_until_next_splash = 0;
  int frames_until_next_burst = 0;
  int fluid_update_tick = 0;
  while (g_running) {
    if (!g_water_enabled) {
      SDL_Delay(20);
      continue;
    }
    for (int i = 0; i < GRID_SIZE; i++) {
      fluid_u_prev[i] = 0.0f;
      fluid_v_prev[i] = 0.0f;
      fluid_d_prev[i] = 0.0f;
    }
    fluid_update_tick++;
    if (fluid_update_tick >= 3) {
      fluid_update_tick = 0;
      for (int j = 2; j <= GRID_N - 1; j++) {
        for (int i = 2; i <= GRID_N - 1; i++) {
          if ((rand() % 60) == 0) { 
            float angle = ((float)rand() / RAND_MAX) * 2.0f * M_PI;
            float force = 10.0f + (((float)rand() / RAND_MAX) * 20.0f);
            fluid_u_prev[IX(i, j)] = cosf(angle) * force;
            fluid_v_prev[IX(i, j)] = sinf(angle) * force;
            fluid_d_prev[IX(i, j)] = 20.0f;
          }
        }
      }
      float dt = 0.1f;
      vel_step(GRID_N, fluid_u, fluid_v, fluid_u_prev, fluid_v_prev, 0.0001f,
               dt);
      dens_step(GRID_N, fluid_d, fluid_d_prev, fluid_u, fluid_v, 0.0001f, dt);
      float total_energy = 0.0f;
      for (int j = 1; j <= GRID_N; j++) {
        for (int i = 1; i <= GRID_N; i++) {
          total_energy += sqrtf(fluid_u[IX(i, j)] * fluid_u[IX(i, j)] +
                                fluid_v[IX(i, j)] * fluid_v[IX(i, j)]);
        }
      }
      total_energy /= (float)GRID_SIZE;
      volume_var = fminf(0.85f, 0.25f + (total_energy * 2.5f));
      number_splashes_var = fminf(180, 20 + (int)(total_energy * 600.0f));
      speed_var = 1.0f + (total_energy * 10.0f);
    }
    generate_audio_frame(buffer, PERIOD_SIZE, volume_var, number_splashes_var,
                         speed_var, min_splash_radius, max_splash_radius);
    if (pulse_write(handle, buffer, sizeof(buffer), "fluid loop one") < 0)
      break;
  }
  pulse_close(&handle);
  return NULL;
}
void *loop_two(void *arg) {
  (void)arg;
  double bubble_decay_rate = 10.0;
  srand((unsigned int)time(NULL));

  SDL_AudioDeviceID handle = pulse_open_playback(
      AUDIO_S16LSB, 2, SAMPLE_RATE, "droplet binaural");

  if (!handle)
    return NULL;

  for (int i = 0; i < NUM_DROPLETS; i++) {
    droplets[i].active = 0;
  }
  int16_t buffer[BUFFER_FRAMES * 2];
  double speed_modifier = 0.6;
  double dt = (1.0 / SAMPLE_RATE / BUBBLE_RATE_HZ) * speed_modifier;
  printf("");
  while (g_running) {
    if (!g_water_enabled) {
      SDL_Delay(20);
      continue;
    }
    for (int f = 0; f < BUFFER_FRAMES; f++) {
      if (rand_double(0.0, 100.0) < (1.5 * speed_modifier)) {
        trigger_droplet();
      }
      double carrier_left = sin(carrier_phase_left) * binaural_volume;
      double carrier_right = sin(carrier_phase_right) * binaural_volume;
      carrier_phase_left += (2.0 * M_PI * carrier_freq_left) / SAMPLE_RATE;
      carrier_phase_right += (2.0 * M_PI * carrier_freq_right) / SAMPLE_RATE;
      if (carrier_phase_left > 2.0 * M_PI)
        carrier_phase_left -= 2.0 * M_PI;
      if (carrier_phase_right > 2.0 * M_PI)
        carrier_phase_right -= 2.0 * M_PI;
      double mixed_left = carrier_left;
      double mixed_right = carrier_right;
      for (int i = 0; i < NUM_DROPLETS; i++) {
        if (droplets[i].active) {
          if (droplets[i].age >= droplets[i].duration) {
            droplets[i].active = 0;
            continue;
          }
          double sweep_end = droplets[i].sweep_start * rand_double(3.0, 6.0);
          droplets[i].sweep_factor = sweep_end / droplets[i].sweep_start;
          double progress = droplets[i].age / droplets[i].duration;
          if (progress >= 1.0) {
            droplets[i].active = 0;
            continue;
          }
          double current_freq =
              droplets[i].sweep_start * pow(droplets[i].sweep_factor, progress);
          double envelope = droplets[i].amplitude *
                            exp(-bubble_decay_rate * progress) *
                            sin(PI * progress);
          double sample_mono = envelope * sin(droplets[i].current_phase);
          droplets[i].current_phase += (2.0 * PI * current_freq) / SAMPLE_RATE;
          if (droplets[i].current_phase > 2.0 * PI) {
            droplets[i].current_phase -= 2.0 * PI;
          }
          droplets[i].current_phase += 2.0 * PI * current_freq * dt;
          if (droplets[i].current_phase > 2.0 * PI) {
            droplets[i].current_phase =
                fmod(droplets[i].current_phase, 2.0 * PI);
          }
          mixed_left += sample_mono * droplets[i].pan_left * MASTER_VOLUME;
          mixed_right += sample_mono * droplets[i].pan_right * MASTER_VOLUME;
          droplets[i].age += dt;
        }
      }
      float history_l = reverb_buffer_l[reverb_idx];
      float history_r = reverb_buffer_r[reverb_idx];
      reverb_buffer_l[reverb_idx] = mixed_left + (history_l * feedback);
      reverb_buffer_r[reverb_idx] = mixed_right + (history_r * feedback);
      float out_l = (mixed_left * dry_mix) + (history_l * wet_mix);
      float out_r = (mixed_right * dry_mix) + (history_r * wet_mix);
      reverb_idx = (reverb_idx + 1) % REVERB_DELAY_SAMPLES;
      if (out_l > 1.0f)
        out_l = 1.0f;
      if (out_l < -1.0f)
        out_l = -1.0f;
      if (out_r > 1.0f)
        out_r = 1.0f;
      if (out_r < -1.0f)
        out_r = -1.0f;
      total_elapsed_time += (1.0 / 44100.0);
      float grid_x = 0.5f + 0.25f * sin(total_elapsed_time * 0.12);
      float grid_y = 0.5f + 0.25f * cos(total_elapsed_time * 0.08);
      int cell_x = (int)(grid_x * (GRID_SIZE - 1));
      int cell_y = (int)(grid_y * (GRID_SIZE - 1));
      float slow_env_drift = sinf(total_elapsed_time * SLOW_LFO_SPEED);
      float dynamic_base_pitch =
          45.0f + ((float)cell_y / (float)GRID_SIZE) * 70.0f;
      float final_base_frequency =
          dynamic_base_pitch + (slow_env_drift * 15.0f);
      float long_term_duration_mod = 1.0f + (slow_env_drift * 0.35f);
      current_grid_density =
          0.00008f + ((float)cell_x / (float)GRID_SIZE) * 0.00018f;
      noise_state ^= (noise_state << 13);
      noise_state ^= (noise_state >> 17);
      noise_state ^= (noise_state << 5);
      float random_roll_L = (float)(noise_state & 0xFFFF) / 65535.0f;
      float random_roll_R = (float)((noise_state >> 16) & 0xFFFF) / 65535.0f;
      if (random_roll_L < current_grid_density) {
        for (int v = 0; v < MAX_POLYPHONY; v++) {
          if (!drops_L[v].active) {
            drops_L[v].active = 1;
            drops_L[v].age = 0.0f;
            drops_L[v].duration = 3000.0f + (random_roll_L * 4000.0f);
            drops_L[v].base_freq =
                current_grid_density + (random_roll_L * 100.0f);
            drops_L[v].amp_envelope = 0.1f + (random_roll_L * 0.4f);
            break;
          }
        }
      }
      if (random_roll_R < current_grid_density) {
        for (int v = 0; v < MAX_POLYPHONY; v++) {
          if (!drops_R[v].active) {
            drops_R[v].active = 1;
            drops_R[v].age = 0.0f;
            drops_R[v].duration = 3000.0f + (random_roll_R * 4000.0f);
            drops_R[v].base_freq =
                current_grid_density + (random_roll_R * 100.0f);
            drops_R[v].amp_envelope = 0.1f + (random_roll_R * 0.4f);
            break;
          }
        }
      }
      float scholastic_water_L = 0.0f;
      float scholastic_water_R = 0.0f;
      for (int v = 0; v < MAX_POLYPHONY; v++) {
        if (drops_L[v].active) {
          drops_L[v].age += 1.0f;
          float progress = drops_L[v].age / drops_L[v].duration;
          float window = sinf(3.14159265f * progress) * (1.0f - progress);
          float local_amp = drops_L[v].amp_envelope * window;
          float dynamic_freq =
              drops_L[v].base_freq * (1.0f + (progress * progress * 0.4f));
          scholastic_water_L +=
              sinf(drops_L[v].age *
                   (2.0f * 3.14159265f * dynamic_freq / 44100.0f)) *
              local_amp;
          if (drops_L[v].age >= drops_L[v].duration)
            drops_L[v].active = 0;
        }
        if (drops_R[v].active) {
          drops_R[v].age += 1.0f;
          float progress = drops_R[v].age / drops_R[v].duration;
          float window = sinf(3.14159265f * progress) * (1.0f - progress);
          float local_amp = drops_R[v].amp_envelope * window;
          float dynamic_freq =
              drops_R[v].base_freq * (1.0f + (progress * progress * 1.6f));
          scholastic_water_R +=
              sinf(drops_R[v].age *
                   (2.0f * 3.14159265f * dynamic_freq / 44100.0f)) *
              local_amp;
          if (drops_R[v].age >= drops_R[v].duration)
            drops_R[v].active = 0;
        }
      }
      int32_t amplified_L =
          (int32_t)(((sin(out_l) * BASTON_WEIGHT) +
                     (scholastic_water_L * SCHOLASTIC_WEIGHT)) *
                    32767.0f * MASTER_VOLUME_GAIN);
      int32_t amplified_R =
          (int32_t)(((sin(out_r) * BASTON_WEIGHT) +
                     (scholastic_water_R * SCHOLASTIC_WEIGHT)) *
                    32767.0f * MASTER_VOLUME_GAIN);
      if (amplified_L > 32767)
        amplified_L = 32767;
      if (amplified_L < -32768)
        amplified_L = -32768;
      if (amplified_R > 32767)
        amplified_R = 32767;
      if (amplified_R < -32768)
        amplified_R = -32768;
      buffer[f * 2] = (int16_t)(amplified_L);
      buffer[f * 2 + 1] = (int16_t)(amplified_R);
    }
    smooth_bubbles_sph(buffer, BUFFER_FRAMES, 1.0f);
    if (pulse_write(handle, buffer, sizeof(buffer),
                    "droplet binaural") < 0)
      break;
  }
  pulse_close(&handle);
  return NULL;
}
typedef struct {
  int active;
  float frequency;
  float phase;
  float amplitude;
  float decay;
  float pan;
} Bubblezx;
static Bubblezx bubble_pool[MAX_BUBBLES];
void init_grid(void) {
  for (int i = 0; i < GRID_SIZE; i++) {
    for (int j = 0; j < GRID_SIZE; j++) {
      grid1[i][j] = 0.0f;
      grid2[i][j] = 0.0f;
    }
  }
  current_grid = &grid1;
  previous_grid = &grid2;
  for (int i = 0; i < MAX_BUBBLES; i++) {
    bubble_pool[i].active = 0;
  }
}
void trigger_minnaert_bubble(float grid_energy, int x, int y) {
  for (int i = 0; i < MAX_BUBBLES; i++) {
    if (!bubble_pool[i].active) {
      float radius = 0.0005f + ((1.0f - grid_energy) * 0.003f);
      bubble_pool[i].active = 1;
      bubble_pool[i].frequency = 3.26f / radius;
      bubble_pool[i].phase = 0.0f;
      bubble_pool[i].amplitude = grid_energy * 0.15f;
      bubble_pool[i].decay =
          expf(-0.04f * bubble_pool[i].frequency / SAMPLE_RATE);
      bubble_pool[i].pan = (float)x / (float)GRID_SIZE;
      break;
    }
  }
}
void render_next_sample(float *out_left, float *out_right) {
  if ((rand() % 1000) < 15) {
    int cx = 5 + rand() % (GRID_SIZE - 10);
    int cy = 5 + rand() % (GRID_SIZE - 10);
    current_grid[cx][cy] += 0.4f + ((float)rand() / (float)RAND_MAX) * 0.6f;
  }
  for (int i = 1; i < GRID_SIZE - 1; i++) {
    for (int j = 1; j < GRID_SIZE - 1; j++) {
      float neighbors = previous_grid[i - 1][j] + previous_grid[i + 1][j] +
                        previous_grid[i][j - 1] + previous_grid[i][j + 1];
      float next_val = (neighbors * C_SPEED) +
                       (previous_grid[i][j] * (2.0f - 4.0f * C_SPEED)) -
                       current_grid[i][j];
      next_val *= DAMPING;
      float velocity = fabsf(next_val - current_grid[i][j]);
      if (velocity > 0.15f && (rand() % 100) < 5) {
        trigger_minnaert_bubble(velocity > 1.0f ? 1.0f : velocity, i, j);
      }
      current_grid[i][j] = next_val;
    }
  }
  float (*tmp)[GRID_SIZE] = current_grid;
  current_grid = previous_grid;
  previous_grid = tmp;
  *out_left = 0.0f;
  *out_right = 0.0f;
  for (int i = 0; i < MAX_BUBBLES; i++) {
    if (bubble_pool[i].active) {
      float wave = sinf(bubble_pool[i].phase) * bubble_pool[i].amplitude;
      *out_left += wave * (1.0f - bubble_pool[i].pan);
      *out_right += wave * bubble_pool[i].pan;
      bubble_pool[i].phase +=
          2.0f * (float)M_PI * bubble_pool[i].frequency / SAMPLE_RATE;
      bubble_pool[i].amplitude *= bubble_pool[i].decay;
      if (bubble_pool[i].amplitude < 0.001f)
        bubble_pool[i].active = 0;
    }
  }
}
void run_soundscape_engine(SDL_AudioDeviceID pcm_handle, float volume) {
  short buffer[BUFFER_SIZEXZ * CHANNELS];
  printf("");
  while (1) {
    for (int i = 0; i < BUFFER_SIZEXZ; i++) {
      float sample_l = 0.0f;
      float sample_r = 0.0f;
      render_next_sample(&sample_l, &sample_r);
      sample_l *= volume;
      sample_r *= volume;
      if (sample_l > 1.0f)
        sample_l = 1.0f;
      if (sample_l < -1.0f)
        sample_l = -1.0f;
      if (sample_r > 1.0f)
        sample_r = 1.0f;
      if (sample_r < -1.0f)
        sample_r = -1.0f;
      buffer[i * 2] = (short)(sample_l * 32767.0f);
      buffer[i * 2 + 1] = (short)(sample_r * 32767.0f);
    }
    if (pulse_write(pcm_handle, buffer, sizeof(buffer),
                    "soundscape engine stereo") < 0)
      break;
  }
}
#define MAX_ACTIVE_BUBBLES 256
#define GRID_SIZEZ 32
#define DAMPING 0.98f
static float last_input_sample = 0.0f;
static float last_filtered_output = 0.0f;
static float last_lpf_output = 0.0f;
const float hpf_alpha = 0.45f;
const float lpf_beta = 0.35f;
float water_grid1[GRID_SIZEZ][GRID_SIZEZ] = {0.0f};
float water_grid2[GRID_SIZEZ][GRID_SIZEZ] = {0.0f};
float (*current_gridz)[GRID_SIZEZ] = water_grid1;
float (*previous_gridz)[GRID_SIZEZ] = water_grid2;
int grid_cooldown[GRID_SIZEZ][GRID_SIZEZ] = {0};
typedef struct {
  int active;
  float current_time;
  float minnaert_freq;
  float decay_rate;
  float pitch_drift;
  float amplitude;
  int sample_delay;
} Bubblexxx;
Bubblexxx bubble_poolxxx[MAX_ACTIVE_BUBBLES];
float generate_roaring_fluid_noisex(float t) {
  float white = ((float)rand() / RAND_MAX) * 2.0f - 1.0f;
  float wave_grid = (sinf(2.0f * M_PI * 7.0f * t) * 0.45f +
                     sinf(2.0f * M_PI * 19.0f * t) * 0.30f +
                     sinf(2.0f * M_PI * 43.0f * t) * 0.15f +
                     sinf(2.0f * M_PI * 110.0f * t) * 0.10f);
  return (wave_grid * 0.7f + white * 0.3f) * 0.12f;
}
void spawn_bounded_bubblex(float volume, float speed, float min_radius,
                           float max_radius) {
  for (int i = 0; i < MAX_ACTIVE_BUBBLES; i++) {
    if (!bubble_poolxxx[i].active) {
      const float gamma = 1.4f;
      const float p_A = 101325.0f;
      const float rho = 1000.0f;
      float radius_range = max_radius - min_radius;
      float target_radius =
          min_radius + (((float)rand() / RAND_MAX) * radius_range);
      float speed_compression = 1.0f / (1.0f + (speed * 0.15f));
      float a = target_radius * speed_compression;
      if (a < 0.0001f)
        a = 0.0001f;
      float freq =
          (1.0f / (2.0f * M_PI * a)) * sqrtf((3.0f * gamma * p_A) / rho);
      bubble_poolxxx[i].minnaert_freq =
          freq + (((float)rand() / RAND_MAX) * 300.0f - 150.0f);
      if (bubble_poolxxx[i].minnaert_freq < 50.0f)
        bubble_poolxxx[i].minnaert_freq = 50.0f;
      bubble_poolxxx[i].active = 1;
      bubble_poolxxx[i].current_time = 0.0f;
      float size_factor = a / 0.01f;
      bubble_poolxxx[i].decay_rate =
          (50.0f + ((float)rand() / RAND_MAX) * 150.0f) *
          (1.0f / (size_factor + 0.5f));
      bubble_poolxxx[i].pitch_drift =
          (0.6f + ((float)rand() / RAND_MAX) * 1.2f) *
          (1.0f / (size_factor + 0.2f));
      bubble_poolxxx[i].sample_delay = rand() % PERIOD_SIZE;
      bubble_poolxxx[i].amplitude =
          (volume * 0.05f) * (0.2f + ((float)rand() / RAND_MAX) * 0.8f);
      break;
    }
  }
}
void update_micro_splash_grid(float volume, float speed, float min_r,
                              float max_r) {
  for (int x = 1; x < GRID_SIZEZ - 1; x++) {
    for (int y = 1; y < GRID_SIZEZ - 1; y++) {
      previous_gridz[x][y] =
          ((current_gridz[x - 1][y] + current_gridz[x + 1][y] +
            current_gridz[x][y - 1] + current_gridz[x][y + 1]) /
           2.0f) -
          previous_gridz[x][y];
      previous_gridz[x][y] *= 0.95f;
    }
  }
  float (*temp)[GRID_SIZEZ] = current_gridz;
  current_gridz = previous_gridz;
  previous_gridz = temp;
  if ((rand() % 100) < 22) {
    int drop_x = 1 + rand() % (GRID_SIZEZ - 2);
    int drop_y = 1 + rand() % (GRID_SIZEZ - 2);
    current_gridz[drop_x][drop_y] += 1.5f;
    if (current_gridz[drop_x][drop_y] > 2.5f) {
      current_gridz[drop_x][drop_y] = 2.5f;
    }
  }
  for (int x = 1; x < GRID_SIZEZ - 1; x++) {
    for (int y = 1; y < GRID_SIZEZ - 1; y++) {
      if (current_gridz[x][y] > 1.1f) {
        spawn_bounded_bubblex(volume, speed, min_r, max_r);
        float excess_energy = current_gridz[x][y] * 0.0f;
        current_gridz[x - 1][y] += excess_energy;
        current_gridz[x + 1][y] += excess_energy;
        current_gridz[x][y - 1] += excess_energy;
        current_gridz[x][y + 1] += excess_energy;
        current_gridz[x][y] *= 0.0f;
      }
      if (current_gridz[x][y] > 3.0f)
        current_gridz[x][y] = 0.0f;
      else if (current_gridz[x][y] < -3.0f)
        current_gridz[x][y] = -0.0f;
    }
  }
}
void generate_audio_framex(float *buffer, int num_samples, float volume,
                           int num_splashes, float speed, float min_r,
                           float max_r) {
  for (int i = 0; i < num_samples; i++)
    buffer[i] = 0.0f;
  float dt = 1.0f / 44100.0f;
  static float last_bubble_sample[MAX_ACTIVE_BUBBLES] = {0.0f};
  static float last_bubble_sample_2[MAX_ACTIVE_BUBBLES] = {0.0f};
  int spawn_count = 3 + (num_splashes / 5);
  for (int b = 0; b < spawn_count; b++) {
    update_micro_splash_grid(volume, speed, min_r, max_r);
  }
  for (int b = 0; b < MAX_ACTIVE_BUBBLES; b++) {
    if (!bubble_poolxxx[b].active)
      continue;
    for (int i = 0; i < num_samples; i++) {
      float t = bubble_poolxxx[b].current_time;
      float envelope = expf(-bubble_poolxxx[b].decay_rate * t);
      float current_freq = bubble_poolxxx[b].minnaert_freq *
                           (1.0f + bubble_poolxxx[b].pitch_drift * t);
      float raw_sample = sinf(2.0f * M_PI * current_freq * t) * envelope *
                         bubble_poolxxx[b].amplitude;
      float alpha = 0.015f;
      float stage1 =
          (alpha * raw_sample) + ((1.0f - alpha) * last_bubble_sample[b]);
      last_bubble_sample[b] = stage1;
      float smudged_sample =
          (alpha * stage1) + ((1.0f - alpha) * last_bubble_sample_2[b]);
      last_bubble_sample_2[b] = smudged_sample;
      float bubble_gain = 70.5f;
      buffer[i] += smudged_sample * bubble_gain;
      bubble_poolxxx[b].current_time += dt;
      if (envelope < 0.001f) {
        bubble_poolxxx[b].active = 0;
        last_bubble_sample[b] = 0.0f;
        last_bubble_sample_2[b] = 0.0f;
      }
    }
  }
  const float volume_boost = 2.5f;
  for (int i = 0; i < num_samples; i++) {
    global_time += 1.0f / SAMPLE_RATE;
    float raw_mix = buffer[i] * volume_boost;
    float lpf_mix = last_lpf_output + lpf_beta * (raw_mix - last_lpf_output);
    last_lpf_output = lpf_mix;
    float hpf_mix =
        hpf_alpha * (last_filtered_output + lpf_mix - last_input_sample);
    last_input_sample = lpf_mix;
    last_filtered_output = hpf_mix;
    buffer[i] = hpf_mix;
    if (buffer[i] > 1.0f)
      buffer[i] = 1.0f;
    else if (buffer[i] < -1.0f)
      buffer[i] = -1.0f;
    else
      buffer[i] = buffer[i] - (1.0f / 3.0f) * powf(buffer[i], 3.0f);
  }
}
void *loop_three(void *arg) {
  (void)arg;
  srand((unsigned int)time(NULL));

  SDL_AudioDeviceID handle = pulse_open_playback(
      AUDIO_F32LSB, 1, SAMPLE_RATE, "bubble loop three");
  float buffer[PERIOD_SIZE];

  for (int i = 0; i < MAX_ACTIVE_BUBBLES; i++)
    bubble_poolxxx[i].active = 0;

  float min_splash_radius = 0.0009f;
  float max_splash_radius = 0.020f;
  float volume_var = 0.75f;
  int number_splashes_var = 30;
  float speed_var = 0.1f;

  if (!handle)
    return NULL;

  while (g_running) {
    if (!g_water_enabled) {
      SDL_Delay(20);
      continue;
    }
    generate_audio_framex(buffer, PERIOD_SIZE, volume_var, number_splashes_var,
                          speed_var, min_splash_radius, max_splash_radius);
    if (pulse_write(handle, buffer, sizeof(buffer), "bubble loop three") < 0)
      break;
  }
  pulse_close(&handle);
  return NULL;
}
#define GAMMA 1.4
#define P0 101325.0
#define RHO 1000.0
double MASTER_VOLUMEV = 0.35;
double DROPLET_MIN_RADIUS =
    0.0004; 
double DROPLET_MAX_RADIUS = 0.050; 
typedef struct {
  int active;
  double amplitude;
  double base_freq; 
  double time;      
  double decay;
  double current_amp;
  double pan_left;
  double pan_right;
  double phase; 
} Bubblevvv;
Bubblevvv bubble_poolvvv[MAX_BUBBLES];
double get_minnaert_freq(double radius) {
  if (radius <= 0.0)
    return 0.0;
  double inside_sqrt = (3.0 * GAMMA * P0) / RHO;
  return (1.0 / (2.0 * PI * radius)) * sqrt(inside_sqrt);
}
void trigger_fluid_bubble() {
  for (int i = 0; i < MAX_BUBBLES; i++) {
    if (!bubble_poolvvv[i].active) {
      double radius_range = DROPLET_MAX_RADIUS - DROPLET_MIN_RADIUS;
      double size_factor = pow((double)rand() / RAND_MAX, 2.5);
      double r = DROPLET_MIN_RADIUS + (size_factor * radius_range);
      bubble_poolvvv[i].base_freq = get_minnaert_freq(r);
      if (bubble_poolvvv[i].base_freq > 14000.0)
        bubble_poolvvv[i].base_freq = 14000.0;
      if (bubble_poolvvv[i].base_freq < 60.0)
        bubble_poolvvv[i].base_freq = 60.0;
      double damping_rate = 0.12 * bubble_poolvvv[i].base_freq + 25.0;
      bubble_poolvvv[i].decay = exp(-damping_rate / SAMPLE_RATE);
      bubble_poolvvv[i].amplitude = 0.003 + ((double)rand() / RAND_MAX) * 0.012;
      bubble_poolvvv[i].current_amp = bubble_poolvvv[i].amplitude;
      bubble_poolvvv[i].time = 0.0;
      bubble_poolvvv[i].phase = 0.0;
      double pan = (double)rand() / RAND_MAX;
      bubble_poolvvv[i].pan_left = sqrt(1.0 - pan);
      bubble_poolvvv[i].pan_right = sqrt(pan);
      bubble_poolvvv[i].active = 1;
      break;
    }
  }
}
void *loop_four(void *arg) {
  (void)arg;
  SDL_AudioDeviceID handle = pulse_open_playback(
      AUDIO_S16LSB, CHANNELS, SAMPLE_RATE, "fluid bubble stereo");
  short buffer[256 * CHANNELS];
  int buffer_size = 256;

  if (!handle)
    return NULL;

  srand(13579);
  printf("");
  while (g_running) {
    if (!g_water_enabled) {
      SDL_Delay(20);
      continue;
    }
    int splashes_to_spawn = rand() % 14;
    for (int s = 0; s < splashes_to_spawn; s++) {
      trigger_fluid_bubble();
    }
    if (((double)rand() / RAND_MAX) < 0.04) {
      int burst = 30 + (rand() % 50);
      for (int k = 0; k < burst; k++) {
        trigger_fluid_bubble();
      }
    }
    for (int i = 0; i < buffer_size; i++) {
      double left_sample = 0.0;
      double right_sample = 0.0;
      for (int b = 0; b < MAX_BUBBLES; b++) {
        if (bubble_poolvvv[b].active) {
          double t = bubble_poolvvv[b].time;
          double pitch_sweep = 1.0 + 0.40 * exp(-140.0 * t);
          double dynamic_freq = bubble_poolvvv[b].base_freq * pitch_sweep;
          bubble_poolvvv[b].phase += (2.0 * PI * dynamic_freq) / SAMPLE_RATE;
          double wave = sin(bubble_poolvvv[b].phase +
                            0.05 * sin(bubble_poolvvv[b].phase));
          bubble_poolvvv[b].current_amp *= bubble_poolvvv[b].decay;
          double signal = wave * bubble_poolvvv[b].current_amp;
          left_sample += signal * bubble_poolvvv[b].pan_left;
          right_sample += signal * bubble_poolvvv[b].pan_right;
          bubble_poolvvv[b].time += 1.0 / SAMPLE_RATE;
          if (bubble_poolvvv[b].current_amp < 0.00001) {
            bubble_poolvvv[b].active = 0;
          }
        }
      }
      left_sample = left_sample / (1.0 + fabs(left_sample));
      right_sample = right_sample / (1.0 + fabs(right_sample));
      buffer[i * CHANNELS] = (short)(left_sample * MASTER_VOLUMEV * 32767.0);
      buffer[i * CHANNELS + 1] =
          (short)(right_sample * MASTER_VOLUMEV * 32767.0);
    }
    if (pulse_write(handle, buffer, sizeof(buffer), "fluid bubble stereo") < 0)
      break;
  }
  pulse_close(&handle);
  return NULL;
}

#include <SDL2/SDL.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define ROYAL_SAMPLE_RATE 48000
#define CHANNELS 2
#define BUFFER_SAMPLES 4096   // Frames per callback (~85ms at 48kHz)
#define CUTOFF_HZ 250.0f      // Matches: lowpass -1 250
#define MAX_EMBER_GRAINS 32

// ============================================================================
// Master Mix & Binaural Beat / Pulse Variables
// ============================================================================
#define NOISE_GAIN              0.42f // Low-pass noise bed volume
#define BINAURAL_BASE_HZ      40.0f  // Carrier tone in Hz (left ear; try 80–200 Hz)
#define BINAURAL_BEAT_HZ        2.0f  // Delta beat frequency in Hz (0.5–4.0 Hz = delta)
#define BINAURAL_GAIN           0.14f // Volume of the binaural tones [0.0..1.0]

// Optional extra amplitude pulsing (set PULSE_DEPTH to 0.0f to disable pulsing)
#define PULSE_RATE_HZ           2.0f  // Pulse rate in Hz (e.g., match BINAURAL_BEAT_HZ)
#define PULSE_DEPTH             0.0f  // Pulse strength: 0.0f (none) to 1.0f (full)
#define PULSE_MODULATES_NOISE   0     // 0 = pulse only binaural tone, 1 = pulse both tone & noise

// ============================================================================
// Fire Sound, Smooth/Crunchy Embers & Pop Variables
// ============================================================================
#define FIRE_GAIN               1.22f // Master volume for the fire layer
#define FIRE_FLAME_VOL          0.07f // Base flame swoosh volume
#define FIRE_POP_GAIN           1.85f // Volume boost on natural log pops

// Smooth + Crunchy Ember Controls (tuned for slightly more crunch + smooth warmth)
#define EMBER_GAIN              1.32f // Overall level of the ember layer
#define EMBER_DENSITY           1.20f // How often crunch clusters spawn (0.2 = sparse, 2.5 = lively)
#define EMBER_CRUNCHINESS       0.76f // 0.0 = gentler/wider spacing, 1.0 = tighter multi-grain crunch
#define EMBER_SMOOTHNESS        0.82f // 0.0 = brighter body, 1.0 = maximum low-pass & soft-clip warmth
#define EMBER_BODY_HZ           680.0f // Low-pass cutoff in Hz (lower = smoother/warmer, e.g. 450–900)

typedef struct {
    int active;
    int age_samples;
    int duration_samples;
    double amp;
    double decay_rate;
} EmberGrain;

typedef struct {
    // PRNG state (xorshift32)
    uint32_t rng_state;

    // Brown noise state (per channel)
    float brown[CHANNELS];

    // Pink noise Paul Kellet filter state (per channel)
    float pink_b0[CHANNELS];
    float pink_b1[CHANNELS];
    float pink_b2[CHANNELS];
    float pink_b3[CHANNELS];
    float pink_b4[CHANNELS];
    float pink_b5[CHANNELS];
    float pink_b6[CHANNELS];

    // 1-pole low-pass filter state (per channel), matching SoX `lowpass -1 <freq>`
    float lp_prev[CHANNELS];
    float lp_alpha;

    // Master noise & binaural beat / pulse parameters
    double noise_gain;
    double base_freq_hz;
    double beat_hz;
    double binaural_gain;
    double pulse_rate_hz;
    double pulse_depth;
    int pulse_modulates_noise;

    // Oscillator phase accumulators (radians, kept in [0, 2*PI))
    double tone_phase[CHANNELS];
    double pulse_phase;

    // Fire sound generator state
    double fire_gain;
    double fire_flame_vol;
    double fire_pop_gain;

    double flame_accumulator;
    double last_swoosh;
    double base_swoosh_alpha;
    double pop_envelope;
    double pop_decay;
    double pop_max_vol;
    long pop_cooldown;
    double pop_filter_alpha;
    double pop_filter_out;
    unsigned long sample_counter;

    // Smooth + crunchy ember grain bank & filters
    double ember_gain;
    double ember_density;
    double ember_crunchiness;
    double ember_smoothness;
    double ember_body_hz;
    double ember_lp_alpha;
    double ember_warm_noise_prev;
    double ember_lp_prev1;
    double ember_lp_prev2;
    int burst_grains_left;
    int burst_gap_samples;
    EmberGrain grains[MAX_EMBER_GRAINS];
} AudioState;

static inline float rand_white(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    // Map to [-1.0, 1.0]
    return ((float)(x & 0x00FFFFFFu) / 8388608.0f) - 1.0f;
}

static inline double rand_unit_sym(uint32_t *state) {
    return (double)rand_white(state);
}

static inline double rand_unit_pos(uint32_t *state) {
    return 0.5 * (rand_unit_sym(state) + 1.0);
}

static inline double soft_clip_tanh(double x, double drive) {
    if (drive <= 0.0001) return x;
    return tanh(x * drive) / tanh(drive);
}

static void update_ember_filter_coeffs(AudioState *s) {
    double smooth = s->ember_smoothness;
    if (smooth < 0.0) smooth = 0.0;
    if (smooth > 1.0) smooth = 1.0;

    // Higher smoothness lowers the effective cutoff slightly for a mellower hearth tone
    double effective_hz = s->ember_body_hz * (1.25 - 0.52 * smooth);
    if (effective_hz < 220.0) effective_hz = 220.0;
    if (effective_hz > 2500.0) effective_hz = 2500.0;

    double dt = 1.0 / (double)ROYAL_SAMPLE_RATE;
    double rc = 1.0 / (2.0 * M_PI * effective_hz);
    s->ember_lp_alpha = dt / (rc + dt);
}

static void spawn_ember_grain(AudioState *s, double amp_scale) {
    for (int i = 0; i < MAX_EMBER_GRAINS; i++) {
        if (!s->grains[i].active) {
            double crunch = s->ember_crunchiness;
            if (crunch < 0.0) crunch = 0.0;
            if (crunch > 1.0) crunch = 1.0;

            // Slightly shorter, crisper grain span (~3.5 ms to ~12 ms)
            double dur_ms = 3.5 + rand_unit_pos(&s->rng_state) * (8.5 - 3.5 * crunch);
            int dur_samples = (int)((dur_ms * 0.001) * (double)ROYAL_SAMPLE_RATE);
            if (dur_samples < 56) dur_samples = 56;

            double base_amp = (0.068 + rand_unit_pos(&s->rng_state) * 0.125) * amp_scale;
            double decay_ms = 1.2 + rand_unit_pos(&s->rng_state) * (3.0 - 1.2 * crunch);
            double decay_samples = decay_ms * 0.001 * (double)ROYAL_SAMPLE_RATE;
            if (decay_samples < 14.0) decay_samples = 14.0;

            s->grains[i].active = 1;
            s->grains[i].age_samples = 0;
            s->grains[i].duration_samples = dur_samples;
            s->grains[i].amp = base_amp;
            s->grains[i].decay_rate = exp(-1.0 / decay_samples);
            return;
        }
    }
}

static inline double next_smooth_crunchy_ember_sample(AudioState *s, double raw_noise) {
    double crunch = s->ember_crunchiness;
    if (crunch < 0.0) crunch = 0.0;
    if (crunch > 1.0) crunch = 1.0;

    double smooth = s->ember_smoothness;
    if (smooth < 0.0) smooth = 0.0;
    if (smooth > 1.0) smooth = 1.0;

    // Warm up the grain source noise so grains stay smooth without harshness
    s->ember_warm_noise_prev += 0.22 * (raw_noise - s->ember_warm_noise_prev);
    double warm_src = s->ember_warm_noise_prev;

    // Thermal wave modulates grain cluster rate gently
    double thermal_wave = 0.5 + 0.3 * sin((double)s->sample_counter * 0.000018) +
                          0.2 * cos((double)s->sample_counter * 0.0000065);
    double chance = (0.0013 * s->ember_density) * (0.4 + 1.4 * thermal_wave);

    // Start a multi-grain cluster ("crunch") or single grain
    if (s->burst_grains_left == 0 && s->burst_gap_samples <= 0) {
        if (rand_unit_pos(&s->rng_state) < chance) {
            int max_cluster = 1 + (int)(crunch * 3.5);
            s->burst_grains_left = 1 + (int)(rand_unit_pos(&s->rng_state) * (double)max_cluster);
            s->burst_gap_samples = 0;
        }
    } else if (s->burst_gap_samples > 0) {
        s->burst_gap_samples--;
    }

    if (s->burst_grains_left > 0 && s->burst_gap_samples <= 0) {
        double cluster_scale = (s->burst_grains_left == 1) ? 1.0 : 0.72;
        spawn_ember_grain(s, cluster_scale);
        s->burst_grains_left--;

        // Slightly tighter spacing between sub-grains for a crunchier feel (0.9–3.8 ms)
        double gap_ms = 0.9 + rand_unit_pos(&s->rng_state) * (2.9 - 1.4 * crunch);
        s->burst_gap_samples = (int)(gap_ms * 0.001 * (double)ROYAL_SAMPLE_RATE);
    }

    // Sum active grains using a smooth raised-cosine window + exponential decay
    double grain_sum = 0.0;
    for (int i = 0; i < MAX_EMBER_GRAINS; i++) {
        EmberGrain *g = &s->grains[i];
        if (!g->active) continue;

        double norm_pos = (double)g->age_samples / (double)g->duration_samples;
        double window = 0.5 * (1.0 - cos(2.0 * M_PI * norm_pos));
        grain_sum += g->amp * window * warm_src;

        g->amp *= g->decay_rate;
        g->age_samples++;
        if (g->age_samples >= g->duration_samples || g->amp < 0.0001) {
            g->active = 0;
        }
    }

    // 2-stage cascade low-pass (12 dB/oct rolloff) for smooth, non-harsh treble
    s->ember_lp_prev1 += s->ember_lp_alpha * (grain_sum - s->ember_lp_prev1);
    s->ember_lp_prev2 += s->ember_lp_alpha * (s->ember_lp_prev1 - s->ember_lp_prev2);

    // Blend 1-pole and 2-pole low-pass based on EMBER_SMOOTHNESS
    double filtered = (1.0 - smooth) * s->ember_lp_prev1 + smooth * s->ember_lp_prev2;

    // Soft saturation rounds peaks smoothly
    double drive = 1.0 + (smooth * 2.1);
    double shaped = soft_clip_tanh(filtered * 2.9, drive) / 2.9;

    return shaped * s->ember_gain;
}

static inline float next_brown(AudioState *s, int ch, float white) {
    // Leaky integrator to prevent long-term DC drift
    s->brown[ch] = 0.998f * s->brown[ch] + 0.02f * white;
    if (s->brown[ch] > 1.0f) s->brown[ch] = 1.0f;
    if (s->brown[ch] < -1.0f) s->brown[ch] = -1.0f;
    return s->brown[ch];
}

static inline float next_pink(AudioState *s, int ch, float white) {
    s->pink_b0[ch] = 0.99886f * s->pink_b0[ch] + white * 0.0555179f;
    s->pink_b1[ch] = 0.99332f * s->pink_b1[ch] + white * 0.0750759f;
    s->pink_b2[ch] = 0.96900f * s->pink_b2[ch] + white * 0.1538520f;
    s->pink_b3[ch] = 0.86650f * s->pink_b3[ch] + white * 0.3104856f;
    s->pink_b4[ch] = 0.55000f * s->pink_b4[ch] + white * 0.5329522f;
    s->pink_b5[ch] = -0.7616f * s->pink_b5[ch] - white * 0.0168980f;

    float pink = s->pink_b0[ch] + s->pink_b1[ch] + s->pink_b2[ch] +
                 s->pink_b3[ch] + s->pink_b4[ch] + s->pink_b5[ch] +
                 s->pink_b6[ch] + white * 0.5362f;
    s->pink_b6[ch] = white * 0.115926f;

    // Normalize roughly into [-1, 1]
    return pink * 0.11f;
}

static inline double next_fire_sample(AudioState *s) {
    s->sample_counter++;

    double raw_noise = rand_unit_sym(&s->rng_state);

    s->flame_accumulator = (s->flame_accumulator + (0.12 * raw_noise)) * 0.98;

    double osc1 = 0.4 * sin((double)s->sample_counter * 0.00004);
    double osc2 = 0.3 * sin((double)s->sample_counter * 0.00012);
    double osc3 = 0.2 * cos((double)s->sample_counter * 0.00045);

    double total_turbulence = osc1 + osc2 + osc3 + (0.1 * raw_noise);
    if (total_turbulence > 1.0) total_turbulence = 1.0;
    if (total_turbulence < -1.0) total_turbulence = -1.0;

    double dynamic_swoosh_alpha = s->base_swoosh_alpha + (total_turbulence * 0.015);
    if (dynamic_swoosh_alpha < 0.01) dynamic_swoosh_alpha = 0.01;

    s->last_swoosh = s->last_swoosh +
                     dynamic_swoosh_alpha * (s->flame_accumulator - s->last_swoosh);

    double current_flame_vol = s->fire_flame_vol + (total_turbulence * 0.02);
    double fire_out = s->last_swoosh * current_flame_vol;

    // Smooth + crunchy ember grains
    fire_out += next_smooth_crunchy_ember_sample(s, raw_noise);

    // Occasional deeper log pops (original firesdl2.c timing & cooldown)
    if (s->pop_cooldown > 0) {
        s->pop_cooldown--;
    }

    if (s->pop_cooldown == 0 && s->pop_envelope <= 0.001) {
        if ((rand_unit_pos(&s->rng_state) * 900000.0) < 2.0) {
            s->pop_envelope = 1.0;
            s->pop_max_vol = 0.25 + (rand_unit_pos(&s->rng_state) * 0.15);
            s->pop_decay = 0.9994 + (rand_unit_pos(&s->rng_state) * 0.0002);
            s->pop_filter_alpha = 0.08 + (rand_unit_pos(&s->rng_state) * 0.06);
            s->pop_cooldown = (long)ROYAL_SAMPLE_RATE * (12 + (int)(rand_unit_pos(&s->rng_state) * 18.0));
        }
    }

    double pop_signal = 0.0;
    if (s->pop_envelope > 0.001) {
        pop_signal = raw_noise * s->pop_envelope * s->pop_max_vol;
        s->pop_envelope *= s->pop_decay;
    }

    s->pop_filter_out = s->pop_filter_out +
                        s->pop_filter_alpha * (pop_signal - s->pop_filter_out);

    fire_out += s->pop_filter_out * s->fire_pop_gain;

    return fire_out * s->fire_gain;
}

static void audio_callback(void *userdata, Uint8 *stream, int len) {
    AudioState *s = (AudioState *)userdata;
    float *out = (float *)stream;
    int total_samples = len / (int)sizeof(float);
    int frames = total_samples / CHANNELS;

    const double two_pi = 2.0 * M_PI;
    const double dt = 1.0 / (double)ROYAL_SAMPLE_RATE;

    // Clamp pulse depth safely to [0.0, 1.0]
    double depth = s->pulse_depth;
    if (depth < 0.0) depth = 0.0;
    if (depth > 1.0) depth = 1.0;

    // Frequencies for left (ch 0) and right (ch 1) channels
    double freq_hz[CHANNELS] = {
        s->base_freq_hz,
        s->base_freq_hz + s->beat_hz
    };

    for (int i = 0; i < frames; i++) {
        // Compute unipolar pulse envelope in [1.0 - depth, 1.0]
        double pulse_wave = 0.5 * (1.0 + cos(s->pulse_phase));
        double pulse_env = (1.0 - depth) + depth * pulse_wave;

        s->pulse_phase += two_pi * s->pulse_rate_hz * dt;
        if (s->pulse_phase >= two_pi) {
            s->pulse_phase = fmod(s->pulse_phase, two_pi);
        }
        if (s->pulse_phase < 0.0) {
            s->pulse_phase = fmod(s->pulse_phase, two_pi) + two_pi;
        }

        // Advance mono fire synthesis once per frame
        double fire_sample = g_fire_enabled ? next_fire_sample(s) : 0.0;

        for (int ch = 0; ch < CHANNELS; ch++) {
            double noise_out = 0.0;
            double tone_out = 0.0;

            if (g_white_noise_enabled) {
                float w = rand_white(&s->rng_state);
                float b = next_brown(s, ch, w);
                float p = next_pink(s, ch, w);

                // Equal mix of brown, pink, and white noise (matches SoX synth order)
                float mixed = (b + p + w) / 3.0f;

                // 1st-order low-pass filter at CUTOFF_HZ
                float lp = s->lp_prev[ch] + s->lp_alpha * (mixed - s->lp_prev[ch]);
                s->lp_prev[ch] = lp;

                // Generate channel sine wave for binaural beat
                double tone = sin(s->tone_phase[ch]) * s->binaural_gain;
                s->tone_phase[ch] += two_pi * freq_hz[ch] * dt;
                if (s->tone_phase[ch] >= two_pi) {
                    s->tone_phase[ch] = fmod(s->tone_phase[ch], two_pi);
                }
                if (s->tone_phase[ch] < 0.0) {
                    s->tone_phase[ch] = fmod(s->tone_phase[ch], two_pi) + two_pi;
                }

                // Apply pulse envelope
                tone_out = tone * pulse_env;
                double noise_base = (double)lp * s->noise_gain;
                noise_out = s->pulse_modulates_noise ? (noise_base * pulse_env) : noise_base;
            }

            double sample = noise_out + tone_out + fire_sample;

            // Clamp safely to [-1.0, 1.0]
            if (sample > 1.0) sample = 1.0;
            if (sample < -1.0) sample = -1.0;

            out[i * CHANNELS + ch] = (float)sample;
        }
    }
}



static int start_royal_audio(SDL_AudioDeviceID *device, AudioState *state) {
    state->rng_state = (uint32_t)time(NULL) ^ (uint32_t)getpid();
    if (state->rng_state == 0) state->rng_state = 0x12345678u;

    state->noise_gain = (double)NOISE_GAIN;
    state->base_freq_hz = (double)BINAURAL_BASE_HZ;
    state->beat_hz = (double)BINAURAL_BEAT_HZ;
    state->binaural_gain = (double)BINAURAL_GAIN;
    state->pulse_rate_hz = (double)PULSE_RATE_HZ;
    state->pulse_depth = (double)PULSE_DEPTH;
    state->pulse_modulates_noise = PULSE_MODULATES_NOISE;

    state->fire_gain = (double)FIRE_GAIN;
    state->fire_flame_vol = (double)FIRE_FLAME_VOL;
    state->fire_pop_gain = (double)FIRE_POP_GAIN;
    state->base_swoosh_alpha = 0.04;
    state->pop_decay = 0.9996;
    state->pop_max_vol = 0.35;
    state->pop_filter_alpha = 0.05;

    state->ember_gain = (double)EMBER_GAIN;
    state->ember_density = (double)EMBER_DENSITY;
    state->ember_crunchiness = (double)EMBER_CRUNCHINESS;
    state->ember_smoothness = (double)EMBER_SMOOTHNESS;
    state->ember_body_hz = (double)EMBER_BODY_HZ;
    update_ember_filter_coeffs(state);

    double rc = 1.0 / (2.0 * M_PI * (double)CUTOFF_HZ);
    double dt = 1.0 / (double)ROYAL_SAMPLE_RATE;
    state->lp_alpha = (float)(dt / (rc + dt));

    SDL_AudioSpec desired = {0};
    desired.freq = ROYAL_SAMPLE_RATE;
    desired.format = AUDIO_F32SYS;
    desired.channels = CHANNELS;
    desired.samples = BUFFER_SAMPLES;
    desired.callback = audio_callback;
    desired.userdata = state;

    *device = SDL_OpenAudioDevice(NULL, 0, &desired, NULL, 0);
    if (*device == 0) {
        fprintf(stderr, "RoyalX SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return -1;
    }
    SDL_PauseAudioDevice(*device, 0);
    return 0;
}


/* Integrated wind synthesizer (from wind.c). */

#define WIND_SAMPLE_RATE 48000
#define WIND_BUFFER_SIZE 1024
#define WIND_PI 3.14159265358979323846

/* -------------------------------------------------------
   SOFT WIND / BABY NOISE SIMULATION
   ------------------------------------------------------- */

#define WIND_MASTER_VOLUME       0.94f
#define WIND_WIND_VOLUME         0.92f
#define WIND_BODY_VOLUME         0.90f
#define WIND_AIR_VOLUME          0.008f

#define WIND_WIND_LOW_CUTOFF     450.0f
#define WIND_WIND_HIGH_CUTOFF    45.0f
#define WIND_BODY_CUTOFF         115.0f
#define WIND_AIR_CUTOFF          650.0f

#define WIND_GUST_MIN            0.12f
#define WIND_GUST_MAX            0.48f

typedef struct {
    float lp1;
    float lp2;
    float lp3;

    float hp_previous;
    float hp_output;

    float body1;
    float body2;

    float air1;
    float air2;

    float pink_b0;
    float pink_b1;
    float pink_b2;
    float pink_b3;
    float pink_b4;
    float pink_b5;
    float pink_b6;

    float stereo_smooth;
} WindChannel;

typedef struct {
    WindChannel left;
    WindChannel right;

    uint32_t random_state;

    float gust;
    float gust_target;
    float gust_timer;

    float slow_wave;
    float wave_speed;
    float wave_target;
} WindEngine;





/* -------------------------------------------------------
   RANDOM GENERATOR
   ------------------------------------------------------- */

static uint32_t wind_random_u32(WindEngine *w)
{
    uint32_t x = w->random_state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    w->random_state = x;
    return x;
}

static float wind_random_float(WindEngine *w)
{
    return (float)(wind_random_u32(w) & 0x00FFFFFF) /
           16777215.0f;
}

static float wind_random_signed(WindEngine *w)
{
    return wind_random_float(w) * 2.0f - 1.0f;
}

/* -------------------------------------------------------
   FILTER COEFFICIENTS
   ------------------------------------------------------- */

static float wind_lowpass_coefficient(float cutoff)
{
    return 1.0f - expf(-2.0f * WIND_PI * cutoff /
                       (float)WIND_SAMPLE_RATE);
}

static float highpass_coefficient(float cutoff)
{
    return expf(-2.0f * WIND_PI * cutoff /
                (float)WIND_SAMPLE_RATE);
}

/* -------------------------------------------------------
   PINK NOISE GENERATOR
   ------------------------------------------------------- */

static float wind_generate_pink_noise(WindEngine *w,
                                 WindChannel *c)
{
    float white = wind_random_signed(w);

    c->pink_b0 =
        0.99886f * c->pink_b0 + white * 0.0555179f;

    c->pink_b1 =
        0.99332f * c->pink_b1 + white * 0.0750759f;

    c->pink_b2 =
        0.96900f * c->pink_b2 + white * 0.1538520f;

    c->pink_b3 =
        0.86650f * c->pink_b3 + white * 0.3104856f;

    c->pink_b4 =
        0.55000f * c->pink_b4 + white * 0.5329522f;

    c->pink_b5 =
        -0.7616f * c->pink_b5 - white * 0.0168980f;

    float pink =
        c->pink_b0 +
        c->pink_b1 +
        c->pink_b2 +
        c->pink_b3 +
        c->pink_b4 +
        c->pink_b5 +
        c->pink_b6 +
        white * 0.5362f;

    c->pink_b6 = white * 0.115926f;

    return pink * 0.11f;
}

/* -------------------------------------------------------
   SOFT WIND TEXTURE
   ------------------------------------------------------- */

static float wind_generate_wind_texture(WindEngine *w,
                                   WindChannel *c)
{
    float input = wind_generate_pink_noise(w, c);

    const float lp = wind_lowpass_coefficient(WIND_WIND_LOW_CUTOFF);
    const float hp = highpass_coefficient(WIND_WIND_HIGH_CUTOFF);

    c->lp1 += lp * (input - c->lp1);
    c->lp2 += lp * (c->lp1 - c->lp2);
    c->lp3 += lp * (c->lp2 - c->lp3);

    float filtered = c->lp3;

    float highpassed =
        hp * (c->hp_output + filtered - c->hp_previous);

    c->hp_previous = filtered;
    c->hp_output = highpassed;

    return highpassed;
}

/* -------------------------------------------------------
   LOW-FREQUENCY WIND BODY
   ------------------------------------------------------- */

static float wind_generate_wind_body(WindEngine *w,
                                WindChannel *c)
{
    float input = wind_generate_pink_noise(w, c);

    float a = wind_lowpass_coefficient(WIND_BODY_CUTOFF);

    c->body1 += a * (input - c->body1);
    c->body2 += a * (c->body1 - c->body2);

    return c->body2;
}

/* -------------------------------------------------------
   VERY QUIET AIR TEXTURE
   ------------------------------------------------------- */

static float wind_generate_air(WindEngine *w,
                          WindChannel *c)
{
    float input = wind_random_signed(w) * 0.08f;

    float a = wind_lowpass_coefficient(WIND_AIR_CUTOFF);

    c->air1 += a * (input - c->air1);
    c->air2 += a * (c->air1 - c->air2);

    return c->air2;
}

/* -------------------------------------------------------
   GUST CONTROL
   ------------------------------------------------------- */

static void wind_update_gust(WindEngine *w, float dt)
{
    w->gust_timer -= dt;

    if (w->gust_timer <= 0.0f) {

        w->gust_timer =
            5.0f + wind_random_float(w) * 8.0f;

        w->gust_target =
            WIND_GUST_MIN +
            wind_random_float(w) * (WIND_GUST_MAX - WIND_GUST_MIN);

        w->wave_target =
            0.015f +
            wind_random_float(w) * 0.025f;
    }

    float smoothing = 1.0f - expf(-dt * 0.35f);

    w->wave_speed +=
        smoothing * (w->wave_target - w->wave_speed);

    w->slow_wave += w->wave_speed;
}

/* -------------------------------------------------------
   CHANNEL INITIALIZATION
   ------------------------------------------------------- */

static void wind_initialize_channel(WindChannel *c)
{
    *c = (WindChannel){0};
}

/* -------------------------------------------------------
   WIND SAMPLE GENERATOR
   ------------------------------------------------------- */

static float wind_generate_channel(WindEngine *w,
                              WindChannel *c,
                              float dt,
                              float stereo_offset)
{
    float texture = wind_generate_wind_texture(w, c);
    float body = wind_generate_wind_body(w, c);
    float air = wind_generate_air(w, c);

    /* Smooth shared gust movement. */
    float gust_smoothing =
        1.0f - expf(-dt * 0.22f);

    w->gust +=
        gust_smoothing * (w->gust_target - w->gust);

    float modulation =
        1.0f +
        sinf(w->slow_wave + stereo_offset) * 0.12f;

    float wind =
        texture * WIND_WIND_VOLUME * w->gust * modulation;

    float low_body =
        body * WIND_BODY_VOLUME * w->gust;

    float soft_air =
        air * WIND_AIR_VOLUME * w->gust;

    float output = wind + low_body + soft_air;

    /* Smooth the final audio signal. */
    c->stereo_smooth +=
        0.018f * (output - c->stereo_smooth);

    return c->stereo_smooth;
}

/* -------------------------------------------------------
   SOFT LIMITER
   ------------------------------------------------------- */

static float wind_soft_limit(float input)
{
    return tanhf(input * 1.25f) / 1.25f;
}

/* -------------------------------------------------------
   SDL AUDIO CALLBACK
   ------------------------------------------------------- */

static void wind_audio_callback(void *userdata,
                           Uint8 *stream,
                           int length)
{
    WindEngine *w = (WindEngine *)userdata;

    float *output = (float *)stream;
    int samples = length / (int)sizeof(float);

    for (int i = 0; i < samples; i += 2) {

        const float dt = 1.0f / (float)WIND_SAMPLE_RATE;

        wind_update_gust(w, dt);

        float left =
            wind_generate_channel(w, &w->left, dt, 0.0f);

        float right =
            wind_generate_channel(w, &w->right, dt, 0.35f);

        float stereo_left =
            left * 0.96f + right * 0.04f;

        float stereo_right =
            right * 0.96f + left * 0.04f;

        stereo_left *= WIND_MASTER_VOLUME;
        stereo_right *= WIND_MASTER_VOLUME;

        output[i] = g_wind_enabled ? wind_soft_limit(stereo_left) : 0.0f;

        if (i + 1 < samples)
            output[i + 1] = g_wind_enabled ? wind_soft_limit(stereo_right) : 0.0f;
    }
}


/* Integrated rock/gravel synthesizer (from rocks.c). */

#define ROCK_SAMPLE_RATE 48000
#define ROCK_BUFFER_SIZE 1024

#define ROCK_MAX_EVENTS 64
#define ROCK_PI 3.14159265358979323846f

/* -------------------------------------------------------
   ROCK / GRAVEL COLLISION SYNTHESIS

   Model:
     - Randomized collision impulses
     - Rounded nonlinear contact pulses
     - Damped low-frequency resonances
     - Filtered friction noise
     - Tiny gravel micro-collisions
     - Random collision clusters

   No prerecorded sounds.
   No metallic bell-like resonances.
   ------------------------------------------------------- */

/* MAIN CONTROLS */

#define ROCK_MASTER_VOLUME       0.75f

#define ROCK_COLLISION_RATE_MIN  0.15f
#define ROCK_COLLISION_RATE_MAX  0.35f

#define ROCK_CLUSTER_CHANCE      0.0f

#define ROCK_MIN_IMPACT          0.15f
#define ROCK_MAX_IMPACT          130.85f

#define ROCK_IMPACT_DURATION_MIN 0.0015f
#define ROCK_IMPACT_DURATION_MAX 0.01f

/* Favor the hard stone transient over the soft gravel wash. */
#define ROCK_BODY_VOLUME         0.95f
#define ROCK_FRICTION_VOLUME     0.56f
#define ROCK_GRAVEL_VOLUME       0.08f

#define ROCK_BODY_CUTOFF         650.0f
#define ROCK_FRICTION_CUTOFF     4500.0f
#define ROCK_GRAVEL_CUTOFF       6500.0f

/* Stereo room reflections. Delays are in samples at 48 kHz. */
#define ROCK_REVERB_BUFFER_SIZE  4096
#define ROCK_REVERB_WET          0.30f
#define ROCK_REVERB_FEEDBACK     0.38f

/* -------------------------------------------------------
   STRUCTURES
   ------------------------------------------------------- */

typedef struct {
    float body;
    float body_velocity;

    float body_frequency;
    float body_decay;

    float body_amplitude;

    float friction_filter;
    float friction_envelope;
    float friction_decay;
    float friction_gain;

    float impact_envelope;
    float impact_decay;
    float impact_gain;

    float pan;

    int active;
    int age;
    int max_age;
} RockEvent;

typedef struct {
    float filter;
    float filter2;

    float envelope;
    float decay;
    float gain;

    float pan;

    int active;
    int age;
    int max_age;
} GravelEvent;

typedef struct {
    RockEvent rocks[ROCK_MAX_EVENTS];
    GravelEvent gravel[ROCK_MAX_EVENTS];

    uint32_t random_state;

    int64_t samples_until_collision;
    int cluster_remaining;

    float gust;
    float gust_target;

    float body_lowpass_l;
    float body_lowpass_r;

    float output_smooth_l;
    float output_smooth_r;

    /* Independent stereo delay network for a short, natural rock-room tail. */
    float reverb_l[ROCK_REVERB_BUFFER_SIZE];
    float reverb_r[ROCK_REVERB_BUFFER_SIZE];
    unsigned int reverb_pos;

    /* Footsteps are synthesized inside this same Earth/Rocks callback. */
    StepEngine footsteps;
} RockEngine;



/* -------------------------------------------------------
   SIGNAL HANDLING
   ------------------------------------------------------- */



/* -------------------------------------------------------
   RANDOM GENERATOR
   ------------------------------------------------------- */

static uint32_t rock_random_u32(RockEngine *r)
{
    uint32_t x = r->random_state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    r->random_state = x;

    return x;
}

static float rock_random_float(RockEngine *r)
{
    return (float)(rock_random_u32(r) & 0x00FFFFFF)
           / 16777215.0f;
}

static float rock_random_signed(RockEngine *r)
{
    return rock_random_float(r) * 2.0f - 1.0f;
}

static float rock_random_range(RockEngine *r,
                          float minimum,
                          float maximum)
{
    return minimum +
           rock_random_float(r) * (maximum - minimum);
}

/* -------------------------------------------------------
   FILTER COEFFICIENT
   ------------------------------------------------------- */

static float rock_lowpass_coefficient(float cutoff)
{
    return 1.0f - expf(
        -2.0f * ROCK_PI * cutoff / ROCK_SAMPLE_RATE
    );
}

/* -------------------------------------------------------
   CREATE MAIN ROCK COLLISION

   Each collision has:
     - Randomized impact duration
     - Low-frequency body
     - Strong damping
     - Brief friction noise

   No high-Q resonators.
   ------------------------------------------------------- */

static void rock_create_collision(RockEngine *r)
{
    RockEvent *event = NULL;

    for (int i = 0; i < ROCK_MAX_EVENTS; i++) {
        if (!r->rocks[i].active) {
            event = &r->rocks[i];
            break;
        }
    }

    if (!event)
        return;

    memset(event, 0, sizeof(*event));

    event->active = 1;

    float impact = rock_random_range(
        r,
        ROCK_MIN_IMPACT,
        ROCK_MAX_IMPACT
    );

    /* Occasional heavier stone impacts. */

    if (rock_random_float(r) < 0.12f) {
        impact *= rock_random_range(r, 1.1f, 1.4f);
    }

    if (impact > 1.0f)
        impact = 1.0f;

    event->pan = rock_random_range(r, 0.05f, 0.95f);

    /* Randomized low-frequency body. */

    event->body_frequency =
        rock_random_range(r, 180.0f, 650.0f);

    event->body_decay =
        rock_random_range(r, 0.025f, 0.085f);

    event->body_amplitude =
        impact * rock_random_range(r, 0.35f, 0.75f);

    /* Damped body impulse. */

    event->body = event->body_amplitude;
    event->body_velocity = 0.0f;

    /* Brief contact envelope. */

    float impact_duration = rock_random_range(
        r,
        ROCK_IMPACT_DURATION_MIN,
        ROCK_IMPACT_DURATION_MAX
    );

    event->impact_envelope = 1.0f;

    event->impact_decay = expf(
        -1.0f / (impact_duration * ROCK_SAMPLE_RATE)
    );

    event->impact_gain =
        impact * rock_random_range(r, 0.10f, 0.35f);

    /* Short friction burst. */

    event->friction_envelope = 1.0f;

    float friction_duration =
        rock_random_range(r, 0.008f, 0.035f);

    event->friction_decay = expf(
        -1.0f / (friction_duration * ROCK_SAMPLE_RATE)
    );

    event->friction_gain =
        impact * rock_random_range(r, 0.05f, 0.16f);

    event->max_age =
        (int)(0.15f * ROCK_SAMPLE_RATE);

    event->age = 0;

    /* Generate smaller gravel contacts around this impact. */

    int small_contacts =
        1 + (int)(rock_random_float(r) * 5.0f);

    for (int i = 0; i < small_contacts; i++) {

        float delay = rock_random_range(r, 0.003f, 0.070f);

        int delay_samples =
            (int)(delay * ROCK_SAMPLE_RATE);

        GravelEvent *g = NULL;

        for (int j = 0; j < ROCK_MAX_EVENTS; j++) {
            if (!r->gravel[j].active) {
                g = &r->gravel[j];
                break;
            }
        }

        if (!g)
            break;

        memset(g, 0, sizeof(*g));

        g->active = 1;

        g->pan = event->pan +
                 rock_random_range(r, -0.18f, 0.18f);

        if (g->pan < 0.0f) g->pan = 0.0f;
        if (g->pan > 1.0f) g->pan = 1.0f;

        g->envelope = 1.0f;

        float duration =
            rock_random_range(r, 0.003f, 0.012f);

        g->decay = expf(
            -1.0f / (duration * ROCK_SAMPLE_RATE)
        );

        g->gain =
            impact * rock_random_range(r, 0.015f, 0.10f);

        g->max_age = delay_samples +
                     (int)(0.035f * ROCK_SAMPLE_RATE);

        g->age = -delay_samples;
    }
}

/* -------------------------------------------------------
   CREATE SMALL GRAVEL COLLISION
   ------------------------------------------------------- */

static void rock_create_gravel(RockEngine *r)
{
    GravelEvent *g = NULL;

    for (int i = 0; i < ROCK_MAX_EVENTS; i++) {
        if (!r->gravel[i].active) {
            g = &r->gravel[i];
            break;
        }
    }

    if (!g)
        return;

    memset(g, 0, sizeof(*g));

    g->active = 1;

    g->pan = rock_random_float(r);

    g->envelope = 1.0f;

    float duration =
        rock_random_range(r, 0.002f, 0.009f);

    g->decay = expf(
        -1.0f / (duration * ROCK_SAMPLE_RATE)
    );

    g->gain = rock_random_range(r, 0.02f, 0.10f);

    g->max_age =
        (int)(0.035f * ROCK_SAMPLE_RATE);

    g->age = 0;
}

/* -------------------------------------------------------
   COLLISION SCHEDULER

   Irregular timing with occasional clusters.
   ------------------------------------------------------- */

static void rock_schedule_next_collision(RockEngine *r)
{
    if (r->cluster_remaining > 0) {

        float delay =
            rock_random_range(r, 0.025f, 0.085f);

        r->samples_until_collision =
            (int64_t)(delay * ROCK_SAMPLE_RATE);

        r->cluster_remaining--;

        return;
    }

    if (rock_random_float(r) < ROCK_CLUSTER_CHANCE) {

        r->cluster_remaining =
            1 + (int)(rock_random_float(r) * 4.0f);

        r->samples_until_collision =
            (int64_t)(
                rock_random_range(r, 0.020f, 0.090f)
                * ROCK_SAMPLE_RATE
            );

        return;
    }

    float rate = rock_random_range(
        r,
        ROCK_COLLISION_RATE_MIN,
        ROCK_COLLISION_RATE_MAX
    );

    float u = rock_random_float(r);

    if (u < 0.0001f)
        u = 0.0001f;

    float interval = -logf(u) / rate;

    r->samples_until_collision =
        (int64_t)(interval * ROCK_SAMPLE_RATE);
}

/* -------------------------------------------------------
   MAIN ROCK BODY

   A damped mass-spring impact.

   This creates a short low-frequency thud rather
   than a ringing metallic resonator.
   ------------------------------------------------------- */

static float rock_update_rock_body(RockEvent *e)
{
    float frequency = e->body_frequency;

    float omega =
        2.0f * ROCK_PI * frequency / ROCK_SAMPLE_RATE;

    float damping =
        expf(-1.0f / (e->body_decay * ROCK_SAMPLE_RATE));

    float stiffness = omega * omega;

    float acceleration =
        -stiffness * e->body -
        2.0f * (1.0f - damping) *
        frequency * e->body_velocity;

    e->body_velocity += acceleration;

    e->body += e->body_velocity;

    /* Additional damping prevents metallic ringing. */

    e->body *= 0.9997f;

    return e->body;
}

/* -------------------------------------------------------
   UPDATE MAIN ROCK EVENT
   ------------------------------------------------------- */

static float rock_update_rock_event(RockEngine *r,
                               RockEvent *e)
{
    if (!e->active)
        return 0.0f;

    float body = rock_update_rock_body(e);

    /* Contact transient. */

    float transient =
        rock_random_signed(r) *
        e->impact_envelope *
        e->impact_gain;

    e->impact_envelope *= e->impact_decay;

    /* Filtered friction noise. */

    float white = rock_random_signed(r);

    float a = rock_lowpass_coefficient(ROCK_FRICTION_CUTOFF);

    e->friction_filter +=
        a * (white - e->friction_filter);

    float friction =
        e->friction_filter *
        e->friction_envelope *
        e->friction_gain;

    e->friction_envelope *= e->friction_decay;

    e->age++;

    if (e->age >= e->max_age)
        e->active = 0;

    return
        body * ROCK_BODY_VOLUME +
        transient * 0.25f +
        friction * ROCK_FRICTION_VOLUME;
}

/* -------------------------------------------------------
   UPDATE GRAVEL EVENT
   ------------------------------------------------------- */

static float rock_update_gravel_event(RockEngine *r,
                                 GravelEvent *g)
{
    if (!g->active)
        return 0.0f;

    if (g->age < 0) {
        g->age++;
        return 0.0f;
    }

    float white = rock_random_signed(r);

    float a = rock_lowpass_coefficient(ROCK_GRAVEL_CUTOFF);

    g->filter += a * (white - g->filter);

    float output =
        g->filter *
        g->envelope *
        g->gain;

    g->envelope *= g->decay;

    g->age++;

    if (g->age >= g->max_age)
        g->active = 0;

    return output * ROCK_GRAVEL_VOLUME;
}

/* -------------------------------------------------------
   SOFT LIMITER
   ------------------------------------------------------- */

static float rock_soft_limit(float input)
{
    return tanhf(input * 1.4f) / 1.4f;
}

/* -------------------------------------------------------
   AUDIO CALLBACK
   ------------------------------------------------------- */

static void rock_audio_callback(void *userdata,
                           Uint8 *stream,
                           int length)
{
    RockEngine *r = (RockEngine *)userdata;

    float *output = (float *)stream;

    int samples = length / sizeof(float);

    for (int i = 0; i < samples; i += 2) {

        r->samples_until_collision--;

        if (r->samples_until_collision <= 0) {

            rock_create_collision(r);

            rock_schedule_next_collision(r);
        }

        float left = 0.0f;
        float right = 0.0f;

        /* Update primary rock collisions. */

        for (int e = 0; e < ROCK_MAX_EVENTS; e++) {

            RockEvent *event = &r->rocks[e];

            if (!event->active)
                continue;

            float sound =
                rock_update_rock_event(r, event);

            float angle = event->pan * ROCK_PI * 0.5f;

            left += sound * cosf(angle);
            right += sound * sinf(angle);
        }

        /* Update small gravel contacts. */

        for (int e = 0; e < ROCK_MAX_EVENTS; e++) {

            GravelEvent *g = &r->gravel[e];

            if (!g->active)
                continue;

            float sound =
                rock_update_gravel_event(r, g);

            float angle = g->pan * ROCK_PI * 0.5f;

            left += sound * cosf(angle);
            right += sound * sinf(angle);
        }

        /*
         * Footsteps are part of the Earth/Rocks generator itself.
         * They share this callback, sample clock, SDL device and key-5 toggle;
         * no second footsteps device or callback is opened.
         */
        StepEngine *steps = &r->footsteps;
        if (steps->next_step <= 0) {
            step_trigger_footstep(steps);
            steps->next_step = step_next_interval(steps);
        }
        steps->next_step--;

        float step_left = 0.0f;
        float step_right = 0.0f;
        for (int v = 0; v < STEP_MAX_VOICES; v++) {
            StepVoice *voice = &steps->voices[v];
            if (!voice->active)
                continue;
            float sample = step_render_voice(steps, voice);
            float pan = step_clampf(voice->pan, -1.0f, 1.0f);
            float angle = (pan + 1.0f) * STEP_PI * 0.25f;
            step_left += sample * cosf(angle);
            step_right += sample * sinf(angle);
        }
        step_left = tanhf(step_left * 1.15f) * 0.80f;
        step_right = tanhf(step_right * 1.15f) * 0.80f;
        left += step_left;
        right += step_right;

        left *= ROCK_MASTER_VOLUME;
        right *= ROCK_MASTER_VOLUME;

        /* Keep the attack crisp; heavy smoothing was rounding off the clack. */
        r->output_smooth_l += 0.72f * (left - r->output_smooth_l);
        r->output_smooth_r += 0.72f * (right - r->output_smooth_r);

        float dry_l = r->output_smooth_l;
        float dry_r = r->output_smooth_r;

        /*
         * Short stereo feedback-delay reverb. The first taps create the
         * audible early reflections; cross-fed feedback supplies a smooth,
         * decaying room tail without turning the impacts into a long echo.
         */
        unsigned int pos = r->reverb_pos;
        unsigned int tap1 = (pos + ROCK_REVERB_BUFFER_SIZE - 1680u) &
                            (ROCK_REVERB_BUFFER_SIZE - 1u);
        unsigned int tap2 = (pos + ROCK_REVERB_BUFFER_SIZE - 2304u) &
                            (ROCK_REVERB_BUFFER_SIZE - 1u);
        unsigned int tap3 = (pos + ROCK_REVERB_BUFFER_SIZE - 3072u) &
                            (ROCK_REVERB_BUFFER_SIZE - 1u);

        float early_l = 0.55f * r->reverb_l[tap1] +
                        0.30f * r->reverb_l[tap2] +
                        0.15f * r->reverb_l[tap3];
        float early_r = 0.55f * r->reverb_r[tap1] +
                        0.30f * r->reverb_r[tap2] +
                        0.15f * r->reverb_r[tap3];

        float cross_l = r->reverb_r[tap1];
        float cross_r = r->reverb_l[tap1];
        r->reverb_l[pos] = dry_l +
            ROCK_REVERB_FEEDBACK * (0.72f * cross_l + 0.28f * early_l);
        r->reverb_r[pos] = dry_r +
            ROCK_REVERB_FEEDBACK * (0.72f * cross_r + 0.28f * early_r);

        float wet_l = early_l;
        float wet_r = early_r;
        float final_l = dry_l * (1.0f - ROCK_REVERB_WET) +
                        wet_l * ROCK_REVERB_WET;
        float final_r = dry_r * (1.0f - ROCK_REVERB_WET) +
                        wet_r * ROCK_REVERB_WET;

        r->reverb_pos = (pos + 1u) & (ROCK_REVERB_BUFFER_SIZE - 1u);

        output[i] = g_earth_enabled ? rock_soft_limit(final_l) : 0.0f;
        if (i + 1 < samples)
            output[i + 1] = g_earth_enabled ? rock_soft_limit(final_r) : 0.0f;
    }
}



/* =========================================================
   BAMBOO CHIMES ENGINE (integrated from bamboo.c)
   ========================================================= */
#define BAMBOO_SAMPLE_RATE 48000
#define BAMBOO_PI 3.14159265358979323846f
#define MAX_VOICES 16
#define NUM_MODES 8
/* =========================================================
   GENERAL SOUND
   ========================================================= */

#define BODY_GAIN               2.58f
#define BODY_ATTACK             0.0015f

#define OUTPUT_GAIN             1.65f
#define OUTPUT_DRIVE            1.00f

#define STEREO_PAN              0.95f

/* =========================================================
   MODE 1 - HOLLOW WOODEN BAMBOO BODY
   ========================================================= */

#define MODE1_FREQ_MIN          240.0f
#define MODE1_FREQ_MAX          330.0f
#define MODE1_GAIN_MIN          0.12f
#define MODE1_GAIN_MAX          0.16f
#define MODE1_DECAY_MIN         0.045f
#define MODE1_DECAY_MAX         0.060f

/* =========================================================
   MODE 2 - WOODY SECONDARY RESONANCE
   ========================================================= */

#define MODE2_FREQ_MIN          480.0f
#define MODE2_FREQ_MAX          680.0f
#define MODE2_GAIN_MIN          0.035f
#define MODE2_GAIN_MAX          0.050f
#define MODE2_DECAY_MIN         0.020f
#define MODE2_DECAY_MAX         0.032f

/* =========================================================
   MODE 3 - WOODEN MIDRANGE
   ========================================================= */

#define MODE3_FREQ_MIN          850.0f
#define MODE3_FREQ_MAX          1150.0f
#define MODE3_GAIN_MIN          0.0030f
#define MODE3_GAIN_MAX          0.0070f
#define MODE3_DECAY_MIN         0.006f
#define MODE3_DECAY_MAX         0.010f

/* =========================================================
   MODE 4 - UPPER RESONANCE
   ========================================================= */

#define MODE4_FREQ_MIN          1550.0f
#define MODE4_FREQ_MAX          2050.0f
#define MODE4_GAIN_MIN          0.0f
#define MODE4_GAIN_MAX          0.0f
#define MODE4_DECAY_MIN         0.025f
#define MODE4_DECAY_MAX         0.050f

/* =========================================================
   MODE 5 - HIGH RESONANCE
   ========================================================= */

#define MODE5_FREQ_MIN          2200.0f
#define MODE5_FREQ_MAX          2850.0f
#define MODE5_GAIN_MIN          0.0f
#define MODE5_GAIN_MAX          0.0f
#define MODE5_DECAY_MIN         0.015f
#define MODE5_DECAY_MAX         0.032f

/* =========================================================
   MODE 6 - VERY HIGH RESONANCE
   ========================================================= */

#define MODE6_FREQ_MIN          2900.0f
#define MODE6_FREQ_MAX          3650.0f
#define MODE6_GAIN_MIN          0.0f
#define MODE6_GAIN_MAX          0.0f
#define MODE6_DECAY_MIN         0.010f
#define MODE6_DECAY_MAX         0.022f

/* =========================================================
   MODE 7 - HIGH FREQUENCY DETAIL
   ========================================================= */

#define MODE7_FREQ_MIN          3800.0f
#define MODE7_FREQ_MAX          4650.0f
#define MODE7_GAIN_MIN          0.0f
#define MODE7_GAIN_MAX          0.0f
#define MODE7_DECAY_MIN         0.007f
#define MODE7_DECAY_MAX         0.015f

/* =========================================================
   MODE 8 - VERY HIGH FREQUENCY DETAIL
   ========================================================= */

#define MODE8_FREQ_MIN          5000.0f
#define MODE8_FREQ_MAX          6200.0f
#define MODE8_GAIN_MIN          0.0f
#define MODE8_GAIN_MAX          0.0f
#define MODE8_DECAY_MIN         0.004f
#define MODE8_DECAY_MAX         0.010f

/* =========================================================
   WOODEN IMPACT
   ========================================================= */

#define IMPACT_ATTACK_MIN       0.0002f
#define IMPACT_ATTACK_MAX       0.0005f

#define IMPACT_DECAY_MIN        0.004f
#define IMPACT_DECAY_MAX        0.007f

#define IMPACT_GAIN_MIN         0.65f
#define IMPACT_GAIN_MAX         0.95f

/* =========================================================
   WOODEN CONTACT TEXTURE
   ========================================================= */

#define WOOD_CONTACT_GAIN       0.85f
#define WOOD_CONTACT_DECAY      0.0038f
#define WOOD_CONTACT_FILTER_HZ  1700.0f

/* =========================================================
   NATURAL FREQUENCY VARIATION
   ========================================================= */

#define FREQUENCY_WOBBLE        0.0f
#define FREQUENCY_WOBBLE_RATE   0.0f

/* =========================================================
   HIT VELOCITY
   ========================================================= */

#define HIT_VELOCITY_MIN        0.38f
#define HIT_VELOCITY_MAX        0.72f

/* =========================================================
   RANDOM HIT TIMING
   ========================================================= */

#define QUICK_HIT_CHANCE        0.00018f
#define QUICK_INTERVAL_MIN      220
#define QUICK_INTERVAL_MAX      5380 

#define NORMAL_INTERVAL_MIN     550
#define NORMAL_INTERVAL_MAX    5450

/* =========================================================
   DATA STRUCTURES
   ========================================================= */

typedef struct
{
    float phase;
    float frequency;
    float amplitude;
    float decay;
    float variation;
} Mode;

typedef struct
{
    int active;

    float age;
    float duration;

    float velocity;
    float pan;

    float impact_attack;
    float impact_decay;
    float impact_gain;

    float contact_filter;

    float wobble_phase;

    uint32_t noise_seed;

    Mode modes[NUM_MODES];

} Voice;

static Voice voices[MAX_VOICES];

static SDL_AudioDeviceID audio_device;

static struct termios old_terminal;
static int terminal_changed = 0;

/* =========================================================
   RANDOM FUNCTIONS
   ========================================================= */

static float random_float(float min, float max)
{
    float r = (float)rand() / (float)RAND_MAX;
    return min + r * (max - min);
}

static int random_int(int min, int max)
{
    return min + rand() % (max - min + 1);
}

/* =========================================================
   PER-VOICE NOISE GENERATOR
   ========================================================= */

static float voice_random(Voice *v)
{
    uint32_t x = v->noise_seed;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    v->noise_seed = x;

    return ((float)(x & 0x00FFFFFF) /
            8388607.5f) - 1.0f;
}

/* =========================================================
   FILTER COEFFICIENT
   ========================================================= */

static float filter_coefficient(float cutoff)
{
    return 1.0f - expf(
        -2.0f * BAMBOO_PI * cutoff / BAMBOO_SAMPLE_RATE
    );
}

/* =========================================================
   MODE INITIALIZATION
   ========================================================= */

static void initialize_mode(
    Mode *m,
    float freq_min,
    float freq_max,
    float gain_min,
    float gain_max,
    float decay_min,
    float decay_max
)
{
    m->phase = 0.0f;

    m->frequency = random_float(
        freq_min,
        freq_max
    );

    m->amplitude = random_float(
        gain_min,
        gain_max
    );

    m->decay = random_float(
        decay_min,
        decay_max
    );

    m->variation = random_float(
        -FREQUENCY_WOBBLE,
        FREQUENCY_WOBBLE
    );
}

/* =========================================================
   CREATE BAMBOO HIT
   ========================================================= */

static void bamboo_hit(void)
{
    int slot = -1;

    for (int i = 0; i < MAX_VOICES; i++)
    {
        if (!voices[i].active)
        {
            slot = i;
            break;
        }
    }

    if (slot < 0)
    {
        slot = 0;

        for (int i = 1; i < MAX_VOICES; i++)
        {
            if (voices[i].age > voices[slot].age)
                slot = i;
        }
    }

    Voice *v = &voices[slot];

    *v = (Voice){0};

    v->active = 1;
    v->duration = 0.16f;

    v->velocity = random_float(
        HIT_VELOCITY_MIN,
        HIT_VELOCITY_MAX
    );

    v->pan = random_float(
        -STEREO_PAN,
        STEREO_PAN
    );

    v->impact_attack = random_float(
        IMPACT_ATTACK_MIN,
        IMPACT_ATTACK_MAX
    );

    v->impact_decay = random_float(
        IMPACT_DECAY_MIN,
        IMPACT_DECAY_MAX
    );

    v->impact_gain = random_float(
        IMPACT_GAIN_MIN,
        IMPACT_GAIN_MAX
    );

    v->wobble_phase = random_float(
        0.0f,
        2.0f * BAMBOO_PI
    );

    v->noise_seed = (uint32_t)rand() + 1u;

    if (v->noise_seed == 0)
        v->noise_seed = 1;

    /* MODE 1 */

    initialize_mode(
        &v->modes[0],
        MODE1_FREQ_MIN, MODE1_FREQ_MAX,
        MODE1_GAIN_MIN, MODE1_GAIN_MAX,
        MODE1_DECAY_MIN, MODE1_DECAY_MAX
    );

    /* MODE 2 */

    initialize_mode(
        &v->modes[1],
        MODE2_FREQ_MIN, MODE2_FREQ_MAX,
        MODE2_GAIN_MIN, MODE2_GAIN_MAX,
        MODE2_DECAY_MIN, MODE2_DECAY_MAX
    );

    /* MODE 3 */

    initialize_mode(
        &v->modes[2],
        MODE3_FREQ_MIN, MODE3_FREQ_MAX,
        MODE3_GAIN_MIN, MODE3_GAIN_MAX,
        MODE3_DECAY_MIN, MODE3_DECAY_MAX
    );

    /* MODE 4 */

    initialize_mode(
        &v->modes[3],
        MODE4_FREQ_MIN, MODE4_FREQ_MAX,
        MODE4_GAIN_MIN, MODE4_GAIN_MAX,
        MODE4_DECAY_MIN, MODE4_DECAY_MAX
    );

    /* MODE 5 */

    initialize_mode(
        &v->modes[4],
        MODE5_FREQ_MIN, MODE5_FREQ_MAX,
        MODE5_GAIN_MIN, MODE5_GAIN_MAX,
        MODE5_DECAY_MIN, MODE5_DECAY_MAX
    );

    /* MODE 6 */

    initialize_mode(
        &v->modes[5],
        MODE6_FREQ_MIN, MODE6_FREQ_MAX,
        MODE6_GAIN_MIN, MODE6_GAIN_MAX,
        MODE6_DECAY_MIN, MODE6_DECAY_MAX
    );

    /* MODE 7 */

    initialize_mode(
        &v->modes[6],
        MODE7_FREQ_MIN, MODE7_FREQ_MAX,
        MODE7_GAIN_MIN, MODE7_GAIN_MAX,
        MODE7_DECAY_MIN, MODE7_DECAY_MAX
    );

    /* MODE 8 */

    initialize_mode(
        &v->modes[7],
        MODE8_FREQ_MIN, MODE8_FREQ_MAX,
        MODE8_GAIN_MIN, MODE8_GAIN_MAX,
        MODE8_DECAY_MIN, MODE8_DECAY_MAX
    );
}

/* =========================================================
   WOODEN CONTACT
   ========================================================= */

static float wooden_contact(Voice *v)
{
    /* A brief, low-passed impact burst: the main wooden "tok". */
    float white = voice_random(v);
    float coefficient = filter_coefficient(WOOD_CONTACT_FILTER_HZ);

    v->contact_filter += coefficient * (white - v->contact_filter);

    float envelope = expf(-v->age / WOOD_CONTACT_DECAY);
    float attack = 1.0f - expf(-v->age / 0.00018f);

    return v->contact_filter * WOOD_CONTACT_GAIN *
           v->impact_gain * envelope * attack;
}

/* =========================================================
   BAMBOO RESONATOR
   ========================================================= */

static float bamboo_resonator(Voice *v)
{
    float body = 0.0f;

    float wobble = 0.0f;

    for (int i = 0; i < NUM_MODES; i++)
    {
        Mode *m = &v->modes[i];

        float envelope =
            expf(-v->age / m->decay);

        float frequency =
            m->frequency *
            (1.0f + wobble + m->variation);

        float sample =
            sinf(m->phase) *
            m->amplitude *
            envelope;

        body += sample;

        m->phase +=
            2.0f * BAMBOO_PI *
            frequency /
            (float)BAMBOO_SAMPLE_RATE;

        if (m->phase >= 2.0f * BAMBOO_PI)
            m->phase -= 2.0f * BAMBOO_PI;
    }

    return body;
}

static void bamboo_audio_callback(void *userdata, Uint8 *stream, int len)
{
    (void)userdata;
    float *output = (float *)stream;
    int frames = len / (sizeof(float) * 2);

    for (int i = 0; i < frames; i++) {
        float left = 0.0f, right = 0.0f;
        for (int j = 0; j < MAX_VOICES; j++) {
            Voice *v = &voices[j];
            if (!v->active) continue;

            float t = v->age;
            float impact = wooden_contact(v);
            float body = bamboo_resonator(v);
            float body_attack = 1.0f - expf(-t / BODY_ATTACK);
            body *= BODY_GAIN * body_attack;
            float signal = (impact + body * v->velocity) *
                           v->velocity * OUTPUT_GAIN;
            float pan_left = sqrtf((1.0f - v->pan) * 0.5f);
            float pan_right = sqrtf((1.0f + v->pan) * 0.5f);
            left += signal * pan_left;
            right += signal * pan_right;

            v->age += 1.0f / (float)BAMBOO_SAMPLE_RATE;
            if (v->age >= v->duration) v->active = 0;
        }
        left *= OUTPUT_DRIVE;
        right *= OUTPUT_DRIVE;
        left = tanhf(left * 1.2f) * 0.95f;
        right = tanhf(right * 1.2f) * 0.95f;
        if (!g_bamboo_enabled) left = right = 0.0f;
        output[i * 2] = left;
        output[i * 2 + 1] = right;
    }
}

/* Integrated procedural bird ambience engine (from birds_interval_update.c). */



#define bird_SAMPLE_RATE 48000
#define bird_NUM_BIRDS 2
#define bird_MAX_VOICES 32
#define bird_PI 3.14159265358979323846

/* ==========================================
   USER SETTINGS
   ========================================== */

#define bird_MASTER_VOLUME       0.05f
#define bird_BIRD_DENSITY        1.0f
#define bird_CHIRP_SPEED         1.0f
#define bird_STEREO_WIDTH        0.85f

/* Time between individual chirps within a bird phrase (seconds).
   Increase these values for more space between chirps.
   Set both to the same value for a fixed interval. */
#define bird_CHIRP_INTERVAL_MIN  0.045f
#define bird_CHIRP_INTERVAL_MAX  1.22f

/* Softer bird vocal characteristics */

#define bird_HARMONIC_AMOUNT     0.045f
#define bird_BREATHINESS         0.006f

/* Vocal resonance */

#define bird_FILTER_Q_MIN        0.65f
#define bird_FILTER_Q_MAX        1.0f

/* Pitch movement */

#define bird_PITCH_DRIFT_MIN     5.0f
#define bird_PITCH_DRIFT_MAX     18.0f

/* ==========================================
   HEAVY STEREO REVERB SETTINGS
   ========================================== */

#define bird_REVERB_ENABLED      1

#define bird_REVERB_WET          0.48f
#define bird_REVERB_DRY          0.72f

/* Longer decay = longer forest echoes */

#define bird_REVERB_DECAY        4.2f

/* Higher values preserve more high frequencies */

#define bird_REVERB_DAMPING      0.24f

/* Stereo separation */

#define bird_REVERB_WIDTH        0.90f

/* bird_Reverb delay lengths */

#define bird_REV_LINES           4
#define bird_REV_MAX_DELAY       2200

static const int bird_reverb_lengths[bird_REV_LINES] = {
    1493, 1601, 1867, 2053
};

/* ==========================================
   RANDOM NUMBER GENERATOR
   ========================================== */

static uint32_t bird_rng_state = 123456789;

static uint32_t bird_random_u32(void)
{
    bird_rng_state ^= bird_rng_state << 13;
    bird_rng_state ^= bird_rng_state >> 17;
    bird_rng_state ^= bird_rng_state << 5;

    return bird_rng_state;
}

static float bird_random_float(void)
{
    return (bird_random_u32() & 0xFFFFFF) / 16777216.0f;
}

static float bird_random_range(float a, float b)
{
    return a + bird_random_float() * (b - a);
}

static int bird_random_int(int a, int b)
{
    return a + (int)(bird_random_u32() % (uint32_t)(b - a + 1));
}

static float bird_clampf(float x, float lo, float hi)
{
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

/* ==========================================
   BIQUAD VOCAL FILTER
   ========================================== */

typedef struct
{
    float b0, b1, b2;
    float a1, a2;

    float z1, z2;

} bird_Biquad;

static void bird_init_bandpass(
    bird_Biquad *f,
    float frequency,
    float q)
{
    float w =
        2.0f * bird_PI * frequency / bird_SAMPLE_RATE;

    float sn = sinf(w);
    float cs = cosf(w);

    float alpha = sn / (2.0f * q);

    float a0 = 1.0f + alpha;

    f->b0 = alpha / a0;
    f->b1 = 0.0f;
    f->b2 = -alpha / a0;

    f->a1 = -2.0f * cs / a0;
    f->a2 = (1.0f - alpha) / a0;

    f->z1 = 0.0f;
    f->z2 = 0.0f;
}

static float bird_process_filter(bird_Biquad *f, float input)
{
    float output = f->b0 * input + f->z1;

    f->z1 =
        f->b1 * input
        - f->a1 * output
        + f->z2;

    f->z2 =
        f->b2 * input
        - f->a2 * output;

    return output;
}

/* ==========================================
   STEREO REVERB ENGINE
   ========================================== */

typedef struct
{
    float buffer[bird_REV_LINES][bird_REV_MAX_DELAY];

    int position[bird_REV_LINES];

    float damping_state[bird_REV_LINES];

    float feedback[bird_REV_LINES];

    float damp_amount;

    float wet;
    float dry;

} bird_Reverb;

/* Global bird_reverb */

static bird_Reverb bird_reverb;

/* ==========================================
   INITIALIZE REVERB
   ========================================== */

static void bird_init_reverb(void)
{
    for (int i = 0; i < bird_REV_LINES; i++)
    {
        bird_reverb.position[i] = 0;

        bird_reverb.damping_state[i] = 0.0f;

        /*
           Calculate feedback from desired
           reverberation time (RT60).
        */

        float delay_seconds =
            (float)bird_reverb_lengths[i] / bird_SAMPLE_RATE;

        bird_reverb.feedback[i] =
            powf(
                10.0f,
                -3.0f * delay_seconds / bird_REVERB_DECAY
            );
    }

    bird_reverb.damp_amount = bird_REVERB_DAMPING;

    bird_reverb.wet = bird_REVERB_WET;
    bird_reverb.dry = bird_REVERB_DRY;
}

/* ==========================================
   PROCESS STEREO REVERB
   ========================================== */

static void bird_process_reverb(
    float input_left,
    float input_right,
    float *output_left,
    float *output_right)
{
#if bird_REVERB_ENABLED

    float input =
        (input_left + input_right) * 0.5f;

    float delayed[bird_REV_LINES];

    /* Read delay lines */

    for (int i = 0; i < bird_REV_LINES; i++)
    {
        delayed[i] =
            bird_reverb.buffer[i][bird_reverb.position[i]];

        /*
           High-frequency damping.
           This removes metallic ringing and
           produces softer natural reflections.
        */

        bird_reverb.damping_state[i] +=
            bird_reverb.damp_amount *
            (delayed[i] - bird_reverb.damping_state[i]);

        delayed[i] = bird_reverb.damping_state[i];
    }

    /*
       Four-channel normalized Hadamard
       feedback matrix.

       Cross-feeding the delay lines produces
       a dense, diffuse bird_reverb tail.
    */

    float feedback[bird_REV_LINES];

    feedback[0] =
        (delayed[0] + delayed[1]
         + delayed[2] + delayed[3]) * 0.5f;

    feedback[1] =
        (delayed[0] - delayed[1]
         + delayed[2] - delayed[3]) * 0.5f;

    feedback[2] =
        (delayed[0] + delayed[1]
         - delayed[2] - delayed[3]) * 0.5f;

    feedback[3] =
        (delayed[0] - delayed[1]
         - delayed[2] + delayed[3]) * 0.5f;

    /* Write feedback into delay lines */

    for (int i = 0; i < bird_REV_LINES; i++)
    {
        float injection =
            input * (i % 2 == 0 ? 0.5f : -0.5f);

        float write_value =
            injection +
            feedback[i] * bird_reverb.feedback[i];

        bird_reverb.buffer[i][bird_reverb.position[i]] =
            write_value;

        bird_reverb.position[i]++;

        if (bird_reverb.position[i] >= bird_reverb_lengths[i])
            bird_reverb.position[i] = 0;
    }

    /*
       Stereo reflection decoding.

       Different combinations of the delay
       lines create a spacious stereo image.
    */

    float wet_left =
        (delayed[0] + delayed[1]
         - delayed[2] - delayed[3]) * 0.5f;

    float wet_right =
        (delayed[0] - delayed[1]
         + delayed[2] - delayed[3]) * 0.5f;

    /* Stereo width adjustment */

    float mid =
        (wet_left + wet_right) * 0.5f;

    float side =
        (wet_left - wet_right) * 0.5f;

    wet_left = mid + side * bird_REVERB_WIDTH;
    wet_right = mid - side * bird_REVERB_WIDTH;

    /* Final wet/dry mix */

    *output_left =
        input_left * bird_reverb.dry
        + wet_left * bird_reverb.wet;

    *output_right =
        input_right * bird_reverb.dry
        + wet_right * bird_reverb.wet;

#else

    *output_left = input_left;
    *output_right = input_right;

#endif
}

/* ==========================================
   BIRD VOICE
   ========================================== */

typedef struct
{
    int active;

    double phase;

    float age;
    float duration;

    float start_freq;
    float end_freq;
    float curve;

    float vibrato_rate;
    float vibrato_depth;

    float drift_rate;
    float drift_depth;
    float drift_phase;

    float trill_rate;
    float trill_depth;

    float harmonic;
    float pan;

    float noise_state;

    float amplitude;

    int type;

    bird_Biquad vocal_filter;

} bird_BirdVoice;

/* ==========================================
   BIRD PERSONALITY
   ========================================== */

typedef struct
{
    float next_event;

    int phrase_notes;

    float frequency_min;
    float frequency_max;

    float pan;

    float personality;

} bird_Bird;

/* ==========================================
   ENGINE
   ========================================== */

typedef struct
{
    bird_Bird birds[bird_NUM_BIRDS];

    bird_BirdVoice voices[bird_MAX_VOICES];

} bird_BirdEngine;

static bird_BirdEngine bird_engine;

/* ==========================================
   INITIALIZATION
   ========================================== */

static void bird_init_engine(void)
{
    float low[bird_NUM_BIRDS] = {
        1600, 2100
    };

    float high[bird_NUM_BIRDS] = {
        2600, 3200
    };

    for (int i = 0; i < bird_NUM_BIRDS; i++)
    {
        bird_Bird *b = &bird_engine.birds[i];

        b->frequency_min = low[i];
        b->frequency_max = high[i];

        b->pan =
            -1.0f + (2.0f * i / (bird_NUM_BIRDS - 1));

        b->personality = bird_random_range(0.7f, 1.4f);

        b->next_event = bird_random_range(0.0f, 2.0f);

        b->phrase_notes = 0;
    }

    for (int i = 0; i < bird_MAX_VOICES; i++)
    {
        bird_engine.voices[i].active = 0;
    }
}

/* ==========================================
   CREATE CHIRP
   ========================================== */

static void bird_create_chirp(bird_Bird *bird)
{
    bird_BirdVoice *v = NULL;

    for (int i = 0; i < bird_MAX_VOICES; i++)
    {
        if (!bird_engine.voices[i].active)
        {
            v = &bird_engine.voices[i];
            break;
        }
    }

    if (!v)
        return;

    v->active = 1;
    v->age = 0.0f;

    v->duration =
        bird_random_range(0.075f, 0.23f)
        / bird_CHIRP_SPEED;

    v->type = bird_random_int(0, 3);

    float base = bird_random_range(
        bird->frequency_min,
        bird->frequency_max
    );

    v->start_freq = base;

    switch (v->type)
    {
        case 0:
            v->end_freq =
                base + bird_random_range(-80, 80);

            v->curve = bird_random_range(0.9f, 1.2f);
            break;

        case 1:
            v->end_freq =
                base * bird_random_range(0.80f, 1.20f);

            v->curve = bird_random_range(0.8f, 1.3f);
            break;

        case 2:
            v->end_freq =
                base + bird_random_range(-180, 180);

            v->curve = bird_random_range(0.9f, 1.2f);
            break;

        default:
            v->end_freq =
                base * bird_random_range(0.90f, 1.10f);

            v->curve = bird_random_range(0.8f, 1.3f);
            break;
    }

    v->vibrato_rate = bird_random_range(9.0f, 19.0f);

    v->vibrato_depth = bird_random_range(0.001f, 0.004f);

    v->drift_rate = bird_random_range(2.0f, 6.0f);

    v->drift_depth = bird_random_range(
        bird_PITCH_DRIFT_MIN,
        bird_PITCH_DRIFT_MAX
    );

    v->drift_phase =
        bird_random_float() * 2.0f * bird_PI;

    v->trill_rate = bird_random_range(20.0f, 42.0f);

    v->trill_depth = bird_random_range(0.12f, 0.35f);

    v->harmonic = bird_random_range(0.5f, 1.0f);

    v->amplitude = bird_random_range(0.55f, 0.9f);

    v->pan =
        bird->pan * bird_STEREO_WIDTH
        + bird_random_range(-0.08f, 0.08f);

    v->pan = bird_clampf(v->pan, -1.0f, 1.0f);

    v->phase =
        bird_random_float() * 2.0 * bird_PI;

    v->noise_state = 0.0f;

    float center =
        (v->start_freq + v->end_freq) * 0.5f;

    bird_init_bandpass(
        &v->vocal_filter,
        center,
        bird_random_range(bird_FILTER_Q_MIN, bird_FILTER_Q_MAX)
    );
}

/* ==========================================
   NATURAL CALL SCHEDULER
   ========================================== */

static void bird_update_birds(void)
{
    for (int i = 0; i < bird_NUM_BIRDS; i++)
    {
        bird_Bird *b = &bird_engine.birds[i];

        if (b->next_event > 0.0f)
            continue;

        if (b->phrase_notes <= 0)
        {
            b->phrase_notes = bird_random_int(2, 8);

            b->next_event =
                bird_random_range(0.8f, 4.0f)
                / bird_BIRD_DENSITY;

            continue;
        }

        bird_create_chirp(b);

        b->phrase_notes--;

        b->next_event =
            bird_random_range(bird_CHIRP_INTERVAL_MIN, bird_CHIRP_INTERVAL_MAX)
            * b->personality
            / bird_CHIRP_SPEED;
    }
}

/* ==========================================
   GENERATE ONE BIRD SAMPLE
   ========================================== */

static float bird_generate_voice(bird_BirdVoice *v)
{
    if (!v->active)
        return 0.0f;

    float t = v->age / v->duration;

    if (t >= 1.0f)
    {
        v->active = 0;
        return 0.0f;
    }

    /* Smooth frequency contour */

    float shaped =
        t * t * (3.0f - 2.0f * t);

    shaped = powf(
        bird_clampf(shaped, 0.0f, 1.0f),
        v->curve
    );

    float freq =
        v->start_freq
        + (v->end_freq - v->start_freq) * shaped;

    /* Natural pitch drift */

    freq += sinf(
        2.0f * bird_PI * v->drift_rate * v->age
        + v->drift_phase
    ) * v->drift_depth;

    freq *= 1.0f + sinf(
        2.0f * bird_PI * v->vibrato_rate * v->age
    ) * v->vibrato_depth;

    freq = bird_clampf(freq, 900.0f, 7000.0f);

    /* Phase */

    v->phase +=
        2.0 * bird_PI * freq / bird_SAMPLE_RATE;

    if (v->phase >= 2.0 * bird_PI)
        v->phase -= 2.0 * bird_PI;

    /* Smooth attack and release */

    float attack = 0.15f;
    float release = 0.30f;

    float envelope = 1.0f;

    if (t < attack)
    {
        float x = t / attack;

        envelope =
            x * x * (3.0f - 2.0f * x);
    }
    else if (t > 1.0f - release)
    {
        float x = (1.0f - t) / release;

        envelope =
            x * x * (3.0f - 2.0f * x);
    }

    /* Softer harmonic waveform */

    float fundamental = sinf(v->phase);

    float second =
        sinf(v->phase * 2.0 + 0.3f);

    float third =
        sinf(v->phase * 3.0 + 0.7f);

    float fourth =
        sinf(v->phase * 4.0 + 1.1f);

    float signal =
        0.90f * fundamental
        + bird_HARMONIC_AMOUNT * v->harmonic * second
        + 0.012f * third
        + 0.003f * fourth;

    /* Cleaner whistle */

    if (v->type == 0)
    {
        signal =
            0.94f * fundamental
            + 0.025f * second
            + 0.006f * third;
    }

    /* Trill modulation */

    float modulation = 1.0f;

    if (v->type == 2)
    {
        modulation =
            1.0f - v->trill_depth *
            (0.5f - 0.5f * sinf(
                2.0f * bird_PI * v->trill_rate * v->age
            ));
    }

    /* Chatter */

    if (v->type == 3)
    {
        float pulse =
            sinf(2.0f * bird_PI * 28.0f * v->age);

        modulation *=
            0.70f + 0.30f * fabsf(pulse);
    }

    /* Filtered breathiness */

    float noise = bird_random_range(-1.0f, 1.0f);

    v->noise_state =
        v->noise_state * 0.92f
        + noise * 0.08f;

    signal += v->noise_state * bird_BREATHINESS;

    /* Resonant vocal filter */

    signal = bird_process_filter(
        &v->vocal_filter,
        signal
    );

    signal *=
        envelope
        * modulation
        * v->amplitude;

    v->age += 1.0f / bird_SAMPLE_RATE;

    return signal;
}

/* ==========================================
   AUDIO CALLBACK
   ========================================== */

static void bird_audio_callback(
    void *userdata,
    Uint8 *stream,
    int length)
{
    (void)userdata;

    float *output = (float *)stream;
    if (!g_birds_enabled) {
        memset(stream, 0, (size_t)length);
        return;
    }

    int frames =
        length / (sizeof(float) * 2);

    for (int i = 0; i < frames; i++)
    {
        float left = 0.0f;
        float right = 0.0f;

        /* Schedule birds */

        bird_update_birds();

        /* Countdown phrase timers */

        for (int b = 0; b < bird_NUM_BIRDS; b++)
        {
            bird_engine.birds[b].next_event -=
                1.0f / bird_SAMPLE_RATE;
        }

        /* Generate bird voices */

        for (int v = 0; v < bird_MAX_VOICES; v++)
        {
            bird_BirdVoice *voice = &bird_engine.voices[v];

            if (!voice->active)
                continue;

            float sample = bird_generate_voice(voice);

            float pan = voice->pan;

            float l =
                sqrtf((1.0f - pan) * 0.5f);

            float r =
                sqrtf((1.0f + pan) * 0.5f);

            left += sample * l;
            right += sample * r;
        }

        /* Apply stereo bird_reverb */

        float wet_left;
        float wet_right;

        bird_process_reverb(
            left,
            right,
            &wet_left,
            &wet_right
        );

        /* Gentle final saturation */

        wet_left = tanhf(wet_left * 0.45f);
        wet_right = tanhf(wet_right * 0.45f);

        output[i * 2] =
            wet_left * bird_MASTER_VOLUME;

        output[i * 2 + 1] =
            wet_right * bird_MASTER_VOLUME;
    }
}




/* Integrated independent rain engine from leaf.c. */








#if defined(__has_include)
#if __has_include(<SDL.h>)

#else

#endif
#else

#endif

#ifndef leaf_M_PI
#define leaf_M_PI 3.14159265358979323846
#endif

#define leaf_SAMPLE_RATE 48000
#define leaf_MAX_DROPS 256
#define leaf_MAX_LEAF_DROPS 64
#define leaf_REVERB_SIZE 16384

/* ============================================================
   RAIN SETTINGS
   All values below are used directly by the audio engine.
   Change these values to customize the sound.
   ============================================================ */

/* MASTER VOLUME */
static float leaf_MASTER_VOLUME = 0.95f;

/* RAIN INTENSITY */
static float leaf_RAIN_INTENSITY = 0.5f;
static float leaf_RAIN_VARIATION_MIN = 0.78f;
static float leaf_RAIN_VARIATION_MAX = 1.12f;

/* AMBIENT RAIN */
static float leaf_AMBIENT_VOLUME = 0.0f;
static float leaf_AMBIENT_BASS = 2.5f;
static float leaf_AMBIENT_MID = 1.4f;
static float leaf_AMBIENT_HIGH = 0.15f;

/* AMBIENT FILTERING */
static float leaf_AMBIENT_BASS_CUTOFF = 0.0015f;
static float leaf_AMBIENT_MID_CUTOFF = 0.018f;
static float leaf_AMBIENT_HIGH_CUTOFF = 0.12f;
static float leaf_AMBIENT_HIGHPASS_CUTOFF = 0.035f;

/* FINE RAIN */
static float leaf_FINE_RAIN_VOLUME = 0.0f;
static float leaf_FINE_RAIN_FILTER = 0.20f;





/* INDIVIDUAL DROPLETS */
   // More gradual fade

/* DROPLET FREQUENCY */


/* SURFACE IMPACTS */


/* RAIN SMOOTHING */





/* INDIVIDUAL DROPLETS */
static float leaf_DROP_DENSITY = 0.1f;
static float leaf_DROP_RATE_BASE = 16.0f;
static float leaf_DROP_RATE_RANGE = 85.0f;

static float leaf_DROP_VOLUME = 0.34f;
static float leaf_DROP_MIN_DURATION = 0.120f; // Rounded, longer liquid contact
static float leaf_DROP_MAX_DURATION = 0.300f;
static float leaf_DROP_MIN_AMPLITUDE = 0.045f;
static float leaf_DROP_MAX_AMPLITUDE = 0.22f;
static float leaf_DROP_ATTACK = 7.0f;         // Rounded 140 ms onset
static float leaf_DROP_DECAY = 3.5f;       

/* DROPLET FREQUENCY */
static float leaf_DROP_FREQUENCY_MIN = 250.0f;
static float leaf_DROP_FREQUENCY_MAX = 2200.0f; // Reduce metallic high frequencies

/*
   ORGANIC DROPLET TONE CONTROLS
   Lower tone/resonance to remove metallic ringing.
   Raise noise/body for a softer, more water-like impact.
*/
static float leaf_DROP_TONE_LEVEL = 0.015f;       // Almost no bell-like pitch
static float leaf_DROP_NOISE_LEVEL = 0.95f;       // Softer liquid body
static float leaf_DROP_PITCH_FALL = 0.05f;
static float leaf_DROP_PITCH_WOBBLE = 0.008f;
static float leaf_DROP_RESONANCE = 0.10f;
static float leaf_DROP_NOISE_SMOOTHING = 0.30f;   // Lower = more lively splash texture
static float leaf_DROP_TRANSIENT_LEVEL = 0.018f;
static float leaf_DROP_TRANSIENT_TIME = 0.045f;
static float leaf_DROP_BODY_LEVEL = 1.10f;
static float leaf_DROP_TAIL_LEVEL = 0.22f;
static float leaf_DROP_ENVELOPE_CURVE = 1.25f;    // Fuller, more natural decay
static float leaf_DROP_SURFACE_VARIATION = 0.40f;

/* SEPARATE LEAF DROPLETS: small drops landing on broad leaves. */
static float leaf_LEAF_DROP_RATE_MIN = 2.5f;      /* events/sec in light leaf_rain */
static float leaf_LEAF_DROP_RATE_MAX = 8.0f;      /* events/sec in heavy leaf_rain */
static float leaf_LEAF_DROP_VOLUME = 0.82f;       /* independent leaf layer loudness */
static float leaf_LEAF_DROP_DURATION_MIN = 0.075f;
static float leaf_LEAF_DROP_DURATION_MAX = 0.155f;
static float leaf_LEAF_DROP_AMPLITUDE_MIN = 0.20f;
static float leaf_LEAF_DROP_AMPLITUDE_MAX = 0.42f;
static float leaf_LEAF_DROP_BODY_HZ_MIN = 900.0f;
static float leaf_LEAF_DROP_BODY_HZ_MAX = 1850.0f;
static float leaf_LEAF_DROP_EDGE_HZ_MIN = 2600.0f;
static float leaf_LEAF_DROP_EDGE_HZ_MAX = 4300.0f;
static float leaf_LEAF_DROP_FLUTTER = 0.24f;      /* soft leaf shiver after contact */
static float leaf_LEAF_DROP_PAN_WIDTH = 0.95f;

/* FLAT, NON-RESONANT DROPLET IMPACT */
/* A short, soft water contact: no leaf flutter, no hard tick, no ringing. */
static float leaf_FLAT_BODY_LEVEL = 1.18f;        // Rounded, soft impact body
static float leaf_FLAT_TRANSIENT_LEVEL = 0.006f;  // Very soft contact edge; avoid ticks
static float leaf_FLAT_TRANSIENT_DECAY = 0.035f;  // Contact edge fades quickly
static float leaf_FLAT_FILTER_HZ = 1050.0f;       // Body brightness; lower = rounder
static float leaf_FLAT_TONE_LEVEL = 0.0f;         // Keep at zero to eliminate ping/ring

/* WATERY SPLASH TAIL -- broadband noise, deliberately non-tonal. */
static float leaf_FLAT_SPLASH_LEVEL = 0.25f;       // Raise for a more audible watery splash
static float leaf_FLAT_SPLASH_FILTER_HZ = 2600.0f; // Lower = softer; higher = brighter droplets
static float leaf_FLAT_SPLASH_DECAY = 0.85f;       // Lower = shorter splash tail
static float leaf_FLAT_SPLASH_BODY_MIX = 0.62f;    // Filtered splash body vs fine spray
static float leaf_FLAT_SPLASH_FINE_LEVEL = 0.018f; // Fine droplets, not hiss
static float leaf_FLAT_MICRODROP_LEVEL = 0.055f;    // Little irregular secondary droplets
static float leaf_FLAT_MICRODROP_RATE = 7.0f;    // Average secondary droplets per second per active hit
static float leaf_FLAT_MICRODROP_DECAY_MIN = 0.025f; // Shortest tiny-droplet decay
static float leaf_FLAT_MICRODROP_DECAY_MAX = 0.060f; // Longest tiny-droplet decay
static float leaf_FLAT_MICRODROP_FILTER_HZ = 1450.0f; // Softens tiny droplet edges
static float leaf_FLAT_DROP_VARIATION = 0.30f;     // Natural variation between individual impacts

/* INDEPENDENT WATER DRIPS -- distinct drops between the larger splashes. */
static float leaf_DRIP_RATE_MIN = 0.45f;             // Drips/sec during light leaf_rain
static float leaf_DRIP_RATE_MAX = 3.20f;             // Drips/sec during heavier leaf_rain
static float leaf_DRIP_VOLUME = 0.22f;               // Separate drip loudness
static float leaf_DRIP_DURATION_MIN = 0.045f;        // Short, soft drop
static float leaf_DRIP_DURATION_MAX = 0.095f;        // Longer, rounder drop
static float leaf_DRIP_FILTER_HZ_MIN = 650.0f;       // Rounded water body
static float leaf_DRIP_FILTER_HZ_MAX = 1450.0f;      // Random drop brightness
static float leaf_DRIP_EDGE_LEVEL = 0.10f;           // Very quiet contact detail
static float leaf_DRIP_TAIL_LEVEL = 0.16f;           // Tiny trailing water movement
static float leaf_DRIP_VARIATION = 0.55f;            // Avoid identical repeated drips
#define leaf_MAX_DRIPS 48

/* PUDDLE RESPONSE: every drop creates a small water-surface reaction. */
#define leaf_MAX_PUDDLE_HITS 128
static float leaf_PUDDLE_HIT_VOLUME = 0.22f;       // Overall puddle response
static float leaf_PUDDLE_PLOP_LEVEL = 0.55f;       // Soft low-mid water contact
static float leaf_PUDDLE_SPLASH_LEVEL = 0.24f;     // Outward splash noise
static float leaf_PUDDLE_RIPPLE_LEVEL = 0.38f;     // Uneven trailing surface movement
static float leaf_PUDDLE_BUBBLE_LEVEL = 0.025f;    // Occasional tiny air bubbles
static float leaf_PUDDLE_RIPPLE_TIME = 0.70f;      // Longer = ripples last longer
static float leaf_PUDDLE_VARIATION = 0.48f;        // Randomize every puddle hit

/* SURFACE IMPACTS */
static float leaf_SURFACE_VOLUME = 0.35f;

/* REVERB */
static float leaf_REVERB_AMOUNT = 0.20f;
static float leaf_REVERB_FEEDBACK = 0.22f;
static float leaf_REVERB_DAMPING = 0.18f;

static int leaf_REVERB_DELAY_LEFT = 6200;
static int leaf_REVERB_DELAY_RIGHT = 7900;

/* RAIN SMOOTHING */
static float leaf_RAIN_SMOOTHNESS = 0.58f;       // Higher = softer, less hash
static float leaf_RAIN_FILTER_CUTOFF = 6800.0f;  // Starting low-pass cutoff
static float leaf_RAIN_FILTER_REDUCTION = 3600.0f; // Smoothness pulls cutoff lower
static float leaf_RAIN_FILTER_FLOOR = 1800.0f;    // Keep droplet body, remove brittle hiss

/* WEATHER VARIATION */
static float leaf_GUST_MIN_INTERVAL = 2.0f;
static float leaf_GUST_MAX_INTERVAL = 8.0f;
static float leaf_GUST_SMOOTHING = 0.00003f;

/* STEREO */
static float leaf_STEREO_WIDTH = 0.95f;

/* OUTPUT SATURATION */
static float leaf_OUTPUT_SATURATION = 0.88f;


/* ============================================================
   ENGINE STRUCTURES
   ============================================================ */

typedef struct {
    float age;
    float duration;
    float amplitude;
    float pan;

    float frequency;
    float phase;

    float filter;
    float splash_filter;
    float micro_filter;
    float micro_env;
    float micro_decay;
    float micro_rate;
    float micro_filter_coeff;
    float filter_coeff;
    float splash_filter_coeff;

    float noise_mix;
    float tone_mix;
    float pitch_wobble;
    float transient_amount;

    int active;

} leaf_Raindrop;


typedef struct {
    float age;
    float duration;
    float amplitude;
    float pan;
    float low;
    float mid;
    float tail;
    float low_coeff;
    float mid_coeff;
    float tail_coeff;
    float decay_rate;
    float edge;
    int active;
} leaf_DripVoice;


typedef struct {
    float age;
    float duration;
    float amplitude;
    float pan;
    float phase;
    float low;
    float mid;
    float high;
    float bubble;
    float low_coeff;
    float mid_coeff;
    float high_coeff;
    float bubble_coeff;
    float bubble_decay;
    int active;
} leaf_PuddleVoice;


typedef struct {

    float current_intensity;
    float target_intensity;
    float gust_timer;

    float lowpass1;
    float lowpass2;
    float lowpass3;

    float highpass_state;
    float fine_filter;

    float smooth_l1;
    float smooth_l2;
    float smooth_l3;
    float smooth_r1;
    float smooth_r2;
    float smooth_r3;

    float smooth_coeff;

    float reverb_damp_l;
    float reverb_damp_r;

    leaf_Raindrop drops[leaf_MAX_DROPS];
    leaf_Raindrop leaf_drops[leaf_MAX_LEAF_DROPS];
    leaf_DripVoice drips[leaf_MAX_DRIPS];
    leaf_PuddleVoice puddle_hits[leaf_MAX_PUDDLE_HITS];

    float reverb_left[leaf_REVERB_SIZE];
    float reverb_right[leaf_REVERB_SIZE];

    int reverb_pos;

    uint32_t rng;

} leaf_RainEngine;


static leaf_RainEngine leaf_rain;


/* ============================================================
   UTILITIES
   ============================================================ */

static float leaf_clamp(float value, float min, float max)
{
    if (value < min)
        return min;

    if (value > max)
        return max;

    return value;
}


static float leaf_filter_coefficient(float cutoff)
{
    cutoff = leaf_clamp(cutoff, 10.0f, leaf_SAMPLE_RATE * 0.45f);

    return 1.0f - expf(
        -2.0f * (float)leaf_M_PI * cutoff / leaf_SAMPLE_RATE
    );
}


/* ============================================================
   RANDOM NUMBER GENERATOR
   ============================================================ */

static uint32_t leaf_random_u32(void)
{
    uint32_t x = leaf_rain.rng;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    leaf_rain.rng = x;

    return x;
}


static float leaf_random_float(void)
{
    return (leaf_random_u32() & 0xFFFFFF) / 16777216.0f;
}


static float leaf_random_range(float min, float max)
{
    return min + leaf_random_float() * (max - min);
}


/* ============================================================
   PUDDLE IMPACT GENERATOR
   Each incoming drop excites a shallow pool: a soft plop, a brief
   irregular splash, then a fading wash of rippling water and tiny
   occasional bubbles. All layers are noise-based, not pitched tones.
   ============================================================ */

static void leaf_spawn_puddle_hit(float amplitude, float pan)
{
    int slot = -1;
    for (int i = 0; i < leaf_MAX_PUDDLE_HITS; ++i) {
        if (!leaf_rain.puddle_hits[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return;

    leaf_PuddleVoice *p = &leaf_rain.puddle_hits[slot];
    memset(p, 0, sizeof(*p));
    p->active = 1;
    p->duration = leaf_random_range(0.55f, 1.00f);
    p->amplitude = amplitude * leaf_random_range(
        1.0f - leaf_PUDDLE_VARIATION, 1.0f + leaf_PUDDLE_VARIATION);
    p->pan = leaf_clamp(pan + leaf_random_range(-0.16f, 0.16f),
                   -leaf_STEREO_WIDTH, leaf_STEREO_WIDTH);
    p->phase = leaf_random_float() * 2.0f * (float)leaf_M_PI;
    p->low_coeff = leaf_filter_coefficient(leaf_random_range(260.0f, 520.0f));
    p->mid_coeff = leaf_filter_coefficient(leaf_random_range(700.0f, 1350.0f));
    p->high_coeff = leaf_filter_coefficient(leaf_random_range(1800.0f, 3200.0f));
    p->bubble_coeff = leaf_filter_coefficient(leaf_random_range(400.0f, 850.0f));
    p->bubble_decay = leaf_random_range(0.018f, 0.045f);
}


static void leaf_process_puddle_hits(float *left, float *right)
{
    for (int i = 0; i < leaf_MAX_PUDDLE_HITS; ++i) {
        leaf_PuddleVoice *p = &leaf_rain.puddle_hits[i];
        if (!p->active)
            continue;

        float t = p->age / p->duration;
        if (t >= 1.0f) {
            p->active = 0;
            continue;
        }

        float noise = leaf_random_range(-1.0f, 1.0f);
        p->low += p->low_coeff * (noise - p->low);
        p->mid += p->mid_coeff * (noise - p->mid);
        p->high += p->high_coeff * (noise - p->high);
        p->bubble += p->bubble_coeff * (noise - p->bubble);

        float attack = 1.0f - expf(-p->age / 0.012f);
        float plop_env = expf(-t * 5.5f) * attack;
        float splash_env = expf(-t * 3.2f) * attack;

        /* Ripple is a noisy surface wash with gentle irregular pulsing,
           not a resonant sine-wave ring. */
        float ripple_pulse = 0.90f + 0.10f *
            sinf(p->phase + p->age * 8.0f);
        float ripple_env = expf(-p->age / fmaxf(leaf_PUDDLE_RIPPLE_TIME, 0.05f)) *
            ripple_pulse * attack;

        /* Rare, quiet bubble flecks make the pool feel liquid. */
        if (leaf_random_float() < 0.65f / (float)leaf_SAMPLE_RATE) {
            float b = leaf_random_range(0.18f, 0.55f);
            if (b > p->bubble_decay) p->bubble_decay = b;
        }
        p->bubble_decay *= expf(-1.0f / (0.028f * leaf_SAMPLE_RATE));
        float bubble_env = p->bubble_decay * expf(-t * 2.5f);

        float plop = p->low * leaf_PUDDLE_PLOP_LEVEL * plop_env;
        float splash = (p->mid * 0.72f + (noise - p->high) * 0.28f) *
            leaf_PUDDLE_SPLASH_LEVEL * splash_env;
        float ripple = (p->low * 0.38f + p->mid * 0.62f) *
            leaf_PUDDLE_RIPPLE_LEVEL * ripple_env;
        float bubble = p->bubble * leaf_PUDDLE_BUBBLE_LEVEL * bubble_env;

        float sample = (plop + splash + ripple + bubble) *
            p->amplitude * leaf_PUDDLE_HIT_VOLUME * leaf_rain.current_intensity;
        float angle = (p->pan + 1.0f) * (float)leaf_M_PI * 0.25f;
        *left += sample * cosf(angle);
        *right += sample * sinf(angle);

        p->age += 1.0f / leaf_SAMPLE_RATE;
    }
}


/* ============================================================
   INITIALIZE ENGINE
   ============================================================ */

static void leaf_rain_init(void)
{
    memset(&leaf_rain, 0, sizeof(leaf_rain));

    leaf_rain.rng = (uint32_t)time(NULL);

    if (leaf_rain.rng == 0)
        leaf_rain.rng = 123456789;

    leaf_rain.current_intensity = leaf_RAIN_INTENSITY;
    leaf_rain.target_intensity = leaf_RAIN_INTENSITY;

    leaf_rain.gust_timer = leaf_GUST_MIN_INTERVAL;

    leaf_rain.smooth_coeff = leaf_filter_coefficient(
        leaf_RAIN_FILTER_CUTOFF -
        leaf_RAIN_SMOOTHNESS * leaf_RAIN_FILTER_REDUCTION
    );
}


/* ============================================================
   CREATE A RANDOM RAINDROP
   ============================================================ */

static void leaf_spawn_drop(void)
{
    int slot = -1;

    for (int i = 0; i < leaf_MAX_DROPS; i++) {

        if (!leaf_rain.drops[i].active) {
            slot = i;
            break;
        }
    }

    if (slot < 0)
        return;

    leaf_Raindrop *d = &leaf_rain.drops[slot];

    memset(d, 0, sizeof(*d));

    d->active = 1;

    d->duration = leaf_random_range(
        leaf_DROP_MIN_DURATION,
        leaf_DROP_MAX_DURATION
    );

    d->amplitude = leaf_random_range(
        leaf_DROP_MIN_AMPLITUDE,
        leaf_DROP_MAX_AMPLITUDE
    );

    d->pan = leaf_random_range(
        -leaf_STEREO_WIDTH,
        leaf_STEREO_WIDTH
    );

    /*
       Use a flat, non-resonant impact profile. Splash is added as
       filtered noise below, not as a resonant surface tone.
    */
    d->frequency = 0.0f;

    d->noise_mix = 0.92f;
    d->tone_mix = leaf_FLAT_TONE_LEVEL;
    d->filter_coeff = leaf_filter_coefficient(leaf_FLAT_FILTER_HZ);
    d->splash_filter_coeff = leaf_filter_coefficient(
        leaf_FLAT_SPLASH_FILTER_HZ * leaf_random_range(0.72f, 1.28f)
    );
    d->micro_decay = leaf_random_range(
        leaf_FLAT_MICRODROP_DECAY_MIN, leaf_FLAT_MICRODROP_DECAY_MAX
    );
    d->micro_filter_coeff = leaf_filter_coefficient(leaf_FLAT_MICRODROP_FILTER_HZ);
    d->micro_rate = leaf_FLAT_MICRODROP_RATE * leaf_random_range(0.55f, 1.45f);

    float surface_variation = leaf_random_range(
        1.0f - leaf_DROP_SURFACE_VARIATION,
        1.0f + leaf_DROP_SURFACE_VARIATION
    );

    d->noise_mix *= leaf_DROP_NOISE_LEVEL * surface_variation;
    d->amplitude *= leaf_random_range(
        1.0f - leaf_FLAT_DROP_VARIATION, 1.0f + leaf_FLAT_DROP_VARIATION
    );
    d->tone_mix *= leaf_DROP_TONE_LEVEL * leaf_DROP_RESONANCE;

    d->pitch_wobble = leaf_random_range(
        -leaf_DROP_PITCH_WOBBLE,
        leaf_DROP_PITCH_WOBBLE
    );

    d->transient_amount = leaf_DROP_TRANSIENT_LEVEL *
        leaf_random_range(0.65f, 1.0f);

    d->filter_coeff =
        d->filter_coeff * (1.0f - leaf_DROP_NOISE_SMOOTHING) +
        leaf_filter_coefficient(leaf_FLAT_FILTER_HZ) * leaf_DROP_NOISE_SMOOTHING;

    d->phase = leaf_random_float() * 2.0f * (float)leaf_M_PI;

    /* The drop lands in a puddle, exciting its own splash/ripple voice. */
    leaf_spawn_puddle_hit(leaf_random_range(0.48f, 0.90f), d->pan);
}


/* ============================================================
   SEPARATE LEAF-DROPLET GENERATOR
   These are independent of the ground/puddle drops. A rounded wet
   contact is followed by a short papery leaf shiver, without a bell tone.
   ============================================================ */
static void leaf_spawn_leaf_drop(void)
{
    int slot = -1;
    for (int i = 0; i < leaf_MAX_LEAF_DROPS; ++i) {
        if (!leaf_rain.leaf_drops[i].active) { slot = i; break; }
    }
    if (slot < 0) return;

    leaf_Raindrop *d = &leaf_rain.leaf_drops[slot];
    memset(d, 0, sizeof(*d));
    d->active = 1;
    d->duration = leaf_random_range(leaf_LEAF_DROP_DURATION_MIN,
                               leaf_LEAF_DROP_DURATION_MAX);
    d->amplitude = leaf_random_range(leaf_LEAF_DROP_AMPLITUDE_MIN,
                                leaf_LEAF_DROP_AMPLITUDE_MAX);
    d->pan = leaf_random_range(-leaf_LEAF_DROP_PAN_WIDTH, leaf_LEAF_DROP_PAN_WIDTH);
    d->filter_coeff = leaf_filter_coefficient(leaf_random_range(
        leaf_LEAF_DROP_BODY_HZ_MIN, leaf_LEAF_DROP_BODY_HZ_MAX));
    d->splash_filter_coeff = leaf_filter_coefficient(leaf_random_range(
        leaf_LEAF_DROP_EDGE_HZ_MIN, leaf_LEAF_DROP_EDGE_HZ_MAX));
    d->phase = leaf_random_float() * 2.0f * (float)leaf_M_PI;
    d->frequency = leaf_random_range(31.0f, 38.0f);
}

static void leaf_process_leaf_drops(float *left, float *right)
{
    for (int i = 0; i < leaf_MAX_LEAF_DROPS; ++i) {
        leaf_Raindrop *d = &leaf_rain.leaf_drops[i];
        if (!d->active) continue;

        float t = d->age / d->duration;
        if (t >= 1.0f) { d->active = 0; continue; }

        float n = leaf_random_range(-1.0f, 1.0f);
        d->filter += d->filter_coeff * (n - d->filter);
        d->splash_filter += d->splash_filter_coeff * (n - d->splash_filter);

        /* Quick liquid contact, then a softer, longer leaf-surface flutter. */
        float attack = 1.0f - expf(-d->age / 0.0028f);
        float contact = expf(-d->age / 0.027f) * attack;
        float flutter_env = expf(-d->age / 0.082f) * attack;
        float flutter = sinf(d->phase + d->age * d->frequency);
        float wet_body = d->filter * 0.78f +
                         (n - d->splash_filter) * 0.22f;
        float leaf_rustle = (d->splash_filter * 0.65f +
                             d->filter * flutter * 0.35f) *
                             leaf_LEAF_DROP_FLUTTER;
        float sample = (wet_body * contact + leaf_rustle * flutter_env) *
                       d->amplitude * leaf_LEAF_DROP_VOLUME *
                       leaf_rain.current_intensity;

        float angle = (d->pan + 1.0f) * (float)leaf_M_PI * 0.25f;
        *left += sample * cosf(angle);
        *right += sample * sinf(angle);
        d->age += 1.0f / leaf_SAMPLE_RATE;
    }
}


/* ============================================================
   INDIVIDUAL DROPLET SYNTHESIS
   ============================================================ */

static void leaf_process_drops(float *left, float *right)
{
    for (int i = 0; i < leaf_MAX_DROPS; i++) {

        leaf_Raindrop *d = &leaf_rain.drops[i];

        if (!d->active)
            continue;

        float progress = d->age / d->duration;

        if (progress >= 1.0f) {
            d->active = 0;
            continue;
        }

        /*
           Soft, non-resonant water contact. The body supplies the rounded
           impact; a separate filtered-noise layer supplies the little
           splash that follows it. Neither layer uses a pitched oscillator,
           so there is no glass/window ping or hollow roof-like note.
        */
        float transient = expf(
            -progress / fmaxf(leaf_FLAT_TRANSIENT_DECAY, 0.001f)
        );

        float remain = fmaxf(0.0f, 1.0f - progress);
        float body_env = powf(remain, leaf_DROP_ENVELOPE_CURVE);
        float attack = fminf(progress * leaf_DROP_ATTACK, 1.0f);
        float body_envelope = attack * body_env;

        /* A gentler, longer envelope restores the watery splash tail. */
        float splash_envelope = powf(remain, 0.72f) *
            expf(-progress * fmaxf(leaf_FLAT_SPLASH_DECAY, 0.05f));
        splash_envelope *= attack;

        float noise = leaf_random_range(-1.0f, 1.0f);
        float micro_noise = leaf_random_range(-1.0f, 1.0f);
        d->filter += d->filter_coeff * (noise - d->filter);
        d->splash_filter += d->splash_filter_coeff *
            (noise - d->splash_filter);
        d->micro_filter += d->micro_filter_coeff *
            (micro_noise - d->micro_filter);

        /*
           A real splash is not one steady noise burst. Add sparse, tiny,
           randomly timed secondary droplets with their own soft envelopes.
           Their attack is smoothed over a fraction of a millisecond to avoid
           clicks, and each event decays independently.
        */
        if (leaf_random_float() < d->micro_rate / (float)leaf_SAMPLE_RATE) {
            float hit = leaf_random_range(0.12f, 0.55f);
            if (hit > d->micro_env)
                d->micro_env = hit;
            d->micro_decay = leaf_random_range(
                leaf_FLAT_MICRODROP_DECAY_MIN, leaf_FLAT_MICRODROP_DECAY_MAX
            );
        }
        d->micro_env *= expf(-1.0f /
            (fmaxf(d->micro_decay, 0.001f) * leaf_SAMPLE_RATE));
        float micro_attack = 1.0f - expf(-progress * d->duration *
            leaf_SAMPLE_RATE / 0.0018f);

        /* Main soft impact body: low-mid filtered noise, not a tone. */
        float flat_body = d->filter * leaf_DROP_NOISE_LEVEL *
            leaf_FLAT_BODY_LEVEL * leaf_DROP_BODY_LEVEL;

        /* Rounded splash plus a restrained fine-spray component. */
        float splash_body = d->splash_filter * leaf_FLAT_SPLASH_BODY_MIX;
        float splash_fine = (noise - d->splash_filter) *
            leaf_FLAT_SPLASH_FINE_LEVEL * 0.45f;
        float splash = (splash_body + splash_fine) *
            leaf_FLAT_SPLASH_LEVEL * leaf_DROP_TAIL_LEVEL;
        float tiny_droplets = d->micro_filter * d->micro_env *
            leaf_FLAT_MICRODROP_LEVEL * micro_attack;

        float contact_edge = noise * leaf_FLAT_TRANSIENT_LEVEL * transient;
        float sample = flat_body * body_envelope +
            splash * splash_envelope +
            tiny_droplets * splash_envelope +
            contact_edge * body_envelope;
        sample *= d->amplitude;
        sample *= leaf_DROP_VOLUME;
        sample *= leaf_SURFACE_VOLUME;
        sample *= leaf_rain.current_intensity;

        float angle =
            (d->pan + 1.0f) * (float)leaf_M_PI * 0.25f;

        *left += sample * cosf(angle);
        *right += sample * sinf(angle);

        d->age += 1.0f / leaf_SAMPLE_RATE;
    }
}


/* ============================================================
   INDEPENDENT DRIP GENERATOR
   These are separate from the broad splash impacts above. Each drip is
   a small, rounded, non-tonal water drop with its own random timing,
   brightness, length and stereo position.
   ============================================================ */

static void leaf_spawn_drip(void)
{
    int slot = -1;
    for (int i = 0; i < leaf_MAX_DRIPS; ++i) {
        if (!leaf_rain.drips[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return;

    leaf_DripVoice *d = &leaf_rain.drips[slot];
    memset(d, 0, sizeof(*d));
    d->active = 1;
    d->duration = leaf_random_range(leaf_DRIP_DURATION_MIN, leaf_DRIP_DURATION_MAX);
    d->amplitude = leaf_random_range(0.55f, 1.0f) *
        leaf_random_range(1.0f - leaf_DRIP_VARIATION, 1.0f + leaf_DRIP_VARIATION);
    d->pan = leaf_random_range(-leaf_STEREO_WIDTH, leaf_STEREO_WIDTH);

    float body_hz = leaf_random_range(leaf_DRIP_FILTER_HZ_MIN, leaf_DRIP_FILTER_HZ_MAX);
    d->low_coeff = leaf_filter_coefficient(body_hz);
    d->mid_coeff = leaf_filter_coefficient(body_hz * leaf_random_range(1.7f, 2.5f));
    d->tail_coeff = leaf_filter_coefficient(body_hz * leaf_random_range(2.5f, 3.8f));
    d->decay_rate = leaf_random_range(4.0f, 6.5f);
    d->edge = leaf_random_range(0.55f, 1.0f);

    /* A distinct drip also makes a smaller, softer puddle response. */
    leaf_spawn_puddle_hit(leaf_random_range(0.24f, 0.48f), d->pan);
}


static void leaf_process_drips(float *left, float *right)
{
    for (int i = 0; i < leaf_MAX_DRIPS; ++i) {
        leaf_DripVoice *d = &leaf_rain.drips[i];
        if (!d->active)
            continue;

        float t = d->age / d->duration;
        if (t >= 1.0f) {
            d->active = 0;
            continue;
        }

        float noise = leaf_random_range(-1.0f, 1.0f);
        d->low += d->low_coeff * (noise - d->low);
        d->mid += d->mid_coeff * (noise - d->mid);
        d->tail += d->tail_coeff * (noise - d->tail);

        /* Fast but softened contact, then a naturally curved decay. */
        float attack = 1.0f - expf(-t * d->duration / 0.0028f);
        float decay = expf(-t * d->decay_rate);
        float envelope = attack * decay;

        /* A little bright water edge followed by a quieter, softer tail. */
        float body = d->low * 0.78f + d->mid * 0.22f;
        float edge = (d->mid - d->low) * leaf_DRIP_EDGE_LEVEL *
            expf(-t * 15.0f) * d->edge;
        float tail = d->tail * leaf_DRIP_TAIL_LEVEL *
            expf(-t * 8.0f);
        float sample = (body + edge + tail) * envelope;
        sample *= d->amplitude * leaf_DRIP_VOLUME * leaf_rain.current_intensity;

        float angle = (d->pan + 1.0f) * (float)leaf_M_PI * 0.25f;
        *left += sample * cosf(angle);
        *right += sample * sinf(angle);

        d->age += 1.0f / leaf_SAMPLE_RATE;
    }
}


/* ============================================================
   AMBIENT RAIN SYNTHESIS
   ============================================================ */

static float leaf_process_ambience(void)
{
    float noise = leaf_random_range(-1.0f, 1.0f);

    /*
       Three frequency layers.
    */

    leaf_rain.lowpass1 +=
        leaf_AMBIENT_BASS_CUTOFF *
        (noise - leaf_rain.lowpass1);

    leaf_rain.lowpass2 +=
        leaf_AMBIENT_MID_CUTOFF *
        (noise - leaf_rain.lowpass2);

    leaf_rain.lowpass3 +=
        leaf_AMBIENT_HIGH_CUTOFF *
        (noise - leaf_rain.lowpass3);

    float pink =
        leaf_rain.lowpass1 * leaf_AMBIENT_BASS +
        leaf_rain.lowpass2 * leaf_AMBIENT_MID +
        leaf_rain.lowpass3 * leaf_AMBIENT_HIGH +
        noise * 0.15f;

    /*
       Fine rainfall high-pass component.
    */

    leaf_rain.highpass_state +=
        leaf_AMBIENT_HIGHPASS_CUTOFF *
        (noise - leaf_rain.highpass_state);

    float high = noise - leaf_rain.highpass_state;

    leaf_rain.fine_filter +=
        leaf_FINE_RAIN_FILTER *
        (high - leaf_rain.fine_filter);

    float fine = leaf_rain.fine_filter;

    float result =
        pink * leaf_AMBIENT_VOLUME +
        fine * leaf_FINE_RAIN_VOLUME;

    return result * leaf_rain.current_intensity;
}


/* ============================================================
   WEATHER VARIATION
   ============================================================ */

static void leaf_update_weather(void)
{
    leaf_rain.gust_timer -= 1.0f / leaf_SAMPLE_RATE;

    if (leaf_rain.gust_timer <= 0.0f) {

        float variation = leaf_random_range(
            leaf_RAIN_VARIATION_MIN,
            leaf_RAIN_VARIATION_MAX
        );

        leaf_rain.target_intensity =
            leaf_RAIN_INTENSITY * variation;

        leaf_rain.gust_timer = leaf_random_range(
            leaf_GUST_MIN_INTERVAL,
            leaf_GUST_MAX_INTERVAL
        );
    }

    leaf_rain.current_intensity +=
        (leaf_rain.target_intensity -
         leaf_rain.current_intensity) *
        leaf_GUST_SMOOTHING;

    leaf_rain.current_intensity = leaf_clamp(
        leaf_rain.current_intensity,
        0.0f,
        1.5f
    );
}


/* ============================================================
   STEREO REVERB WITH DAMPING
   ============================================================ */

static void leaf_process_reverb(
    float input_left,
    float input_right,
    float *output_left,
    float *output_right)
{
    int delay_left = (int)leaf_clamp(
        (float)leaf_REVERB_DELAY_LEFT,
        1.0f,
        leaf_REVERB_SIZE - 1.0f
    );

    int delay_right = (int)leaf_clamp(
        (float)leaf_REVERB_DELAY_RIGHT,
        1.0f,
        leaf_REVERB_SIZE - 1.0f
    );

    int read_left =
        (leaf_rain.reverb_pos - delay_left + leaf_REVERB_SIZE)
        % leaf_REVERB_SIZE;

    int read_right =
        (leaf_rain.reverb_pos - delay_right + leaf_REVERB_SIZE)
        % leaf_REVERB_SIZE;

    float delayed_left =
        leaf_rain.reverb_left[read_left];

    float delayed_right =
        leaf_rain.reverb_right[read_right];

    /*
       Damping removes harsh high frequencies
       from repeated reflections.
    */

    float damping = leaf_clamp(
        leaf_REVERB_DAMPING,
        0.001f,
        1.0f
    );

    leaf_rain.reverb_damp_l +=
        damping * (delayed_left - leaf_rain.reverb_damp_l);

    leaf_rain.reverb_damp_r +=
        damping * (delayed_right - leaf_rain.reverb_damp_r);

    float feedback = leaf_clamp(
        leaf_REVERB_FEEDBACK,
        0.0f,
        0.85f
    );

    leaf_rain.reverb_left[leaf_rain.reverb_pos] =
        input_left + leaf_rain.reverb_damp_r * feedback;

    leaf_rain.reverb_right[leaf_rain.reverb_pos] =
        input_right + leaf_rain.reverb_damp_l * feedback;

    *output_left =
        input_left + delayed_left * leaf_REVERB_AMOUNT;

    *output_right =
        input_right + delayed_right * leaf_REVERB_AMOUNT;

    leaf_rain.reverb_pos++;

    if (leaf_rain.reverb_pos >= leaf_REVERB_SIZE)
        leaf_rain.reverb_pos = 0;
}


/* ============================================================
   TWO-POLE RAIN SMOOTHING
   ============================================================ */

static float leaf_smooth_rain_sample(
    float input,
    float *state1,
    float *state2,
    float *state3)
{
    /* Three cascaded one-pole low-pass stages remove harsh broadband edges. */
    *state1 += leaf_rain.smooth_coeff * (input - *state1);
    *state2 += leaf_rain.smooth_coeff * (*state1 - *state2);
    *state3 += leaf_rain.smooth_coeff * (*state2 - *state3);
    return *state3;
}


/* ============================================================
   AUDIO CALLBACK
   ============================================================ */

static void leaf_audio_callback(
    void *userdata,
    Uint8 *stream,
    int length)
{
    (void)userdata;

    if (!g_rain_enabled) {
        memset(stream, 0, (size_t)length);
        return;
    }

    float *output = (float *)stream;

    int frames = length / (sizeof(float) * 2);

    /*
       Calculate smoothing coefficient once per callback,
       rather than once per individual audio sample.
    */

    float cutoff =
        leaf_RAIN_FILTER_CUTOFF -
        leaf_RAIN_SMOOTHNESS * leaf_RAIN_FILTER_REDUCTION;

    cutoff = leaf_clamp(cutoff, leaf_RAIN_FILTER_FLOOR, leaf_RAIN_FILTER_CUTOFF);
    leaf_rain.smooth_coeff = leaf_filter_coefficient(cutoff);

    for (int i = 0; i < frames; i++) {

        leaf_update_weather();

        float left = 0.0f;
        float right = 0.0f;

        /*
           Ambient rainfall.
        */

        float ambience = leaf_process_ambience();

        left += ambience;
        right += ambience;

        /*
           Random droplet arrival rate.
        */

        float drop_rate =
            leaf_DROP_RATE_BASE +
            leaf_DROP_RATE_RANGE *
            leaf_DROP_DENSITY *
            leaf_rain.current_intensity;

        float probability =
            drop_rate / leaf_SAMPLE_RATE;

        if (leaf_random_float() < probability)
            leaf_spawn_drop();

        /*
           Individual raindrops.
        */

        leaf_process_drops(&left, &right);

        /* A second, independent stream of droplets landing on leaves. */
        float leaf_intensity = leaf_clamp(leaf_rain.current_intensity, 0.0f, 1.5f) / 1.5f;
        float leaf_rate = leaf_LEAF_DROP_RATE_MIN +
            (leaf_LEAF_DROP_RATE_MAX - leaf_LEAF_DROP_RATE_MIN) * leaf_intensity;
        if (leaf_random_float() < leaf_rate / leaf_SAMPLE_RATE)
            leaf_spawn_leaf_drop();
        leaf_process_leaf_drops(&left, &right);

        /*
           Independent sparse drips: these occur between splash impacts,
           rather than being attached to each splash event.
        */
        float intensity = leaf_clamp(leaf_rain.current_intensity, 0.0f, 1.5f) / 1.5f;
        float drip_rate = leaf_DRIP_RATE_MIN +
            (leaf_DRIP_RATE_MAX - leaf_DRIP_RATE_MIN) * intensity;
        if (leaf_random_float() < drip_rate / leaf_SAMPLE_RATE)
            leaf_spawn_drip();
        leaf_process_drips(&left, &right);

        /* Every impact now excites a shallow puddle response. */
        leaf_process_puddle_hits(&left, &right);

        /*
           Reverb.
        */

        float wet_left;
        float wet_right;

        leaf_process_reverb(
            left,
            right,
            &wet_left,
            &wet_right
        );

        /*
           Stereo smoothing.
        */

        wet_left = leaf_smooth_rain_sample(
            wet_left,
            &leaf_rain.smooth_l1,
            &leaf_rain.smooth_l2,
            &leaf_rain.smooth_l3
        );

        wet_right = leaf_smooth_rain_sample(
            wet_right,
            &leaf_rain.smooth_r1,
            &leaf_rain.smooth_r2,
            &leaf_rain.smooth_r3
        );

        /*
           Master volume.
        */

        wet_left *= leaf_MASTER_VOLUME;
        wet_right *= leaf_MASTER_VOLUME;

        /*
           Soft saturation.
        */

        wet_left = tanhf(
            wet_left * leaf_OUTPUT_SATURATION
        );

        wet_right = tanhf(
            wet_right * leaf_OUTPUT_SATURATION
        );

        output[i * 2] = wet_left;
        output[i * 2 + 1] = wet_right;
    }
}




static void print_controls(void) {

    /* Redraw a clean, vertically aligned selection menu. */
    printf("\033[2J\033[3J\033[1;1H");
    printf("\n  Synthetic SOUNDscape\n");
    printf("  --------------------\n\n");
    printf("  🌫️   [1] White noise : %s\n", g_white_noise_enabled ? "ON" : "OFF");
    printf("  🔥  [2] Fire        : %s\n", g_fire_enabled ? "ON" : "OFF");
    printf("  💧  [3] Water       : %s\n", g_water_enabled ? "ON" : "OFF");
    printf("  🌬️   [4] Wind        : %s\n", g_wind_enabled ? "ON" : "OFF");
    printf("  🌍  [5] Earth       : %s\n", g_earth_enabled ? "ON" : "OFF");
    printf("  🎋  [6] Bamboo      : %s\n", g_bamboo_enabled ? "ON" : "OFF");
    printf("  🐦  [7] Birds       : %s\n", g_birds_enabled ? "ON" : "OFF");
    printf("  🌧️   [8] Rain        : %s\n", g_rain_enabled ? "ON" : "OFF");
    printf("  🚪  [Q] Quit\n\n");
    printf("  Press a number to toggle an engine.\n");
    fflush(stdout);
}

int main(void) {
    srand((unsigned int)time(NULL));
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);

    if (SDL_Init(SDL_INIT_AUDIO) < 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    /* Keep the original soundscape's independent synthesis threads. */
    setpriority(PRIO_PROCESS, 0, -16);

    AudioState royal_state = {0};
    SDL_AudioDeviceID royal_device = 0;
    if (start_royal_audio(&royal_device, &royal_state) != 0) {
        SDL_Quit();
        return 1;
    }

    /* Start wind and rock audio as independent SDL streams, like their originals. */
    WindEngine wind_state = {0};
    wind_state.random_state = 0xA341316Cu;
    wind_state.gust = wind_state.gust_target = 0.20f;
    wind_state.gust_timer = 5.0f;
    wind_state.wave_speed = 0.018f;
    wind_state.wave_target = 0.025f;
    wind_initialize_channel(&wind_state.left);
    wind_initialize_channel(&wind_state.right);
    SDL_AudioSpec wind_spec = {0};
    wind_spec.freq = WIND_SAMPLE_RATE;
    wind_spec.format = AUDIO_F32SYS;
    wind_spec.channels = 2;
    wind_spec.samples = WIND_BUFFER_SIZE;
    wind_spec.callback = wind_audio_callback;
    wind_spec.userdata = &wind_state;
    SDL_AudioDeviceID wind_device = SDL_OpenAudioDevice(NULL, 0, &wind_spec, NULL, 0);
    if (!wind_device) fprintf(stderr, "Wind audio unavailable: %s\n", SDL_GetError());
    else SDL_PauseAudioDevice(wind_device, 0);

    RockEngine rock_state = {0};
    rock_state.random_state = 0xA341316Cu;
    rock_state.samples_until_collision = ROCK_SAMPLE_RATE;
    SDL_AudioSpec rock_spec = {0};
    rock_spec.freq = ROCK_SAMPLE_RATE;
    rock_spec.format = AUDIO_F32SYS;
    rock_spec.channels = 2;
    rock_spec.samples = ROCK_BUFFER_SIZE;
    rock_spec.callback = rock_audio_callback;
    rock_spec.userdata = &rock_state;
    SDL_AudioDeviceID rock_device = SDL_OpenAudioDevice(NULL, 0, &rock_spec, NULL, 0);
    if (!rock_device) fprintf(stderr, "Rock audio unavailable: %s\n", SDL_GetError());
    else SDL_PauseAudioDevice(rock_device, 0);

    /* Initialize footsteps as a sub-engine of the Earth/Rocks generator. */
    rock_state.footsteps.rng =
        (uint32_t)time(NULL) ^ (uint32_t)(uintptr_t)&rock_state.footsteps;
    if (rock_state.footsteps.rng == 0)
        rock_state.footsteps.rng = 0x12345678u;
    rock_state.footsteps.left_foot =
        step_random_u32(&rock_state.footsteps) & 1;
    rock_state.footsteps.cadence = 0.46f;
    rock_state.footsteps.cadence_target = 0.46f;
    rock_state.footsteps.next_step = STEP_SAMPLE_RATE / 3;

    SDL_AudioSpec bamboo_spec = {0};
    bamboo_spec.freq = BAMBOO_SAMPLE_RATE;
    bamboo_spec.format = AUDIO_F32SYS;
    bamboo_spec.channels = 2;
    bamboo_spec.samples = 1024;
    bamboo_spec.callback = bamboo_audio_callback;
    SDL_AudioDeviceID bamboo_device =
        SDL_OpenAudioDevice(NULL, 0, &bamboo_spec, NULL, 0);
    if (!bamboo_device)
        fprintf(stderr, "Bamboo audio unavailable: %s\n", SDL_GetError());
    else
        SDL_PauseAudioDevice(bamboo_device, 0);

    SDL_AudioSpec birds_spec = {0};
    birds_spec.freq = bird_SAMPLE_RATE;
    birds_spec.format = AUDIO_F32SYS;
    birds_spec.channels = 2;
    birds_spec.samples = 512;
    birds_spec.callback = bird_audio_callback;
    birds_spec.userdata = &bird_engine;
    SDL_AudioDeviceID birds_device =
        SDL_OpenAudioDevice(NULL, 0, &birds_spec, NULL, 0);
    if (!birds_device)
        fprintf(stderr, "Bird audio unavailable: %s\n", SDL_GetError());
    else {
        bird_init_engine();
        bird_init_reverb();
        SDL_PauseAudioDevice(birds_device, 0);
    }


    /* Independent rain stream integrated from leaf.c; key 8 toggles it. */
    leaf_rain_init();
    SDL_AudioSpec rain_spec = {0};
    rain_spec.freq = leaf_SAMPLE_RATE;
    rain_spec.format = AUDIO_F32SYS;
    rain_spec.channels = 2;
    rain_spec.samples = 512;
    rain_spec.callback = leaf_audio_callback;
    SDL_AudioDeviceID rain_device =
        SDL_OpenAudioDevice(NULL, 0, &rain_spec, NULL, 0);
    if (!rain_device)
        fprintf(stderr, "Rain audio unavailable: %s\n", SDL_GetError());
    else
        SDL_PauseAudioDevice(rain_device, 0);

    int bamboo_next_hit = random_int(NORMAL_INTERVAL_MIN, NORMAL_INTERVAL_MAX);
    Uint32 bamboo_last_hit = SDL_GetTicks();

    pthread_t water_threads[4];
    int started[4] = {0};
    void *(*water_engines[4])(void *) = {
        loop_one, loop_two, loop_three, loop_four
    };

    for (int i = 0; i < 4; ++i) {
        if (pthread_create(&water_threads[i], NULL, water_engines[i], NULL) == 0) {
            started[i] = 1;
        } else {
            fprintf(stderr, "Could not start water engine thread %d.\n", i + 1);
        }
    }

    struct termios old_term, raw_term;
    int terminal_changed = 0;
    if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &old_term) == 0) {
        raw_term = old_term;
        raw_term.c_lflag &= (tcflag_t) ~(ICANON | ECHO);
        raw_term.c_cc[VMIN] = 0;
        raw_term.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw_term) == 0)
            terminal_changed = 1;
    }

    print_controls();

    while (g_running) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(STDIN_FILENO, &readfds);
        struct timeval timeout = {0, 100000};
        int ready = select(STDIN_FILENO + 1, &readfds, NULL, NULL, &timeout);

        if (ready > 0 && FD_ISSET(STDIN_FILENO, &readfds)) {
            char key;
            ssize_t n = read(STDIN_FILENO, &key, 1);
            if (n == 1) {
                if (key == '1') g_white_noise_enabled = !g_white_noise_enabled;
                else if (key == '2') g_fire_enabled = !g_fire_enabled;
                else if (key == '3') g_water_enabled = !g_water_enabled;
                else if (key == '4') g_wind_enabled = !g_wind_enabled;
                else if (key == '5') g_earth_enabled = !g_earth_enabled;
                else if (key == '6') g_bamboo_enabled = !g_bamboo_enabled;
                else if (key == '7') g_birds_enabled = !g_birds_enabled;
                else if (key == '8') g_rain_enabled = !g_rain_enabled;
                else if (key == 'q' || key == 'Q') g_running = 0;
                print_controls();
            }
        }

        /* Randomized bamboo strikes; disabling pauses new strikes. */
        if (g_bamboo_enabled && bamboo_device) {
            Uint32 now = SDL_GetTicks();
            if ((Uint32)(now - bamboo_last_hit) >= (Uint32)bamboo_next_hit) {
                SDL_LockAudioDevice(bamboo_device);
                bamboo_hit();
                SDL_UnlockAudioDevice(bamboo_device);
                if (random_float(0.0f, 1.0f) < QUICK_HIT_CHANCE)
                    bamboo_next_hit = random_int(QUICK_INTERVAL_MIN, QUICK_INTERVAL_MAX);
                else
                    bamboo_next_hit = random_int(NORMAL_INTERVAL_MIN, NORMAL_INTERVAL_MAX);
                bamboo_last_hit = now;
            }
        } else {
            bamboo_last_hit = SDL_GetTicks();
        }
    }

    if (terminal_changed)
        tcsetattr(STDIN_FILENO, TCSANOW, &old_term);

    /* Stop and join every water engine before SDL is shut down. */
    g_running = 0;
    for (int i = 0; i < 4; ++i) {
        if (started[i])
            pthread_join(water_threads[i], NULL);
    }

    if (wind_device) { SDL_PauseAudioDevice(wind_device, 1); SDL_CloseAudioDevice(wind_device); }
    if (rock_device) { SDL_PauseAudioDevice(rock_device, 1); SDL_CloseAudioDevice(rock_device); }
    if (bamboo_device) { SDL_PauseAudioDevice(bamboo_device, 1); SDL_CloseAudioDevice(bamboo_device); }
    if (birds_device) { SDL_PauseAudioDevice(birds_device, 1); SDL_CloseAudioDevice(birds_device); }
    if (rain_device) { SDL_PauseAudioDevice(rain_device, 1); SDL_CloseAudioDevice(rain_device); }
    if (royal_device) {
        SDL_PauseAudioDevice(royal_device, 1);
        SDL_CloseAudioDevice(royal_device);
    }
    printf("\nCleaning up...\n");
    SDL_Quit();
    return 0;
}
