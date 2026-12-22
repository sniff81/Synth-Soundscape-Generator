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
static volatile sig_atomic_t g_cave_enabled = 0;
static volatile sig_atomic_t g_bamboo_enabled = 0;
static volatile sig_atomic_t g_birds_enabled = 0;
static volatile sig_atomic_t g_rain_enabled = 0;
static volatile sig_atomic_t g_crickets_enabled = 0;
static volatile sig_atomic_t g_ocean_enabled = 0;

/* Per-preset output levels: 0.0 = muted, 1.0 = original level.
   The most recently selected preset number is the active U/D target. */
static volatile float preset_volume[10] = {
    1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
    1.0f, 1.0f, 1.0f, 1.0f, 1.0f
};
static int selected_preset = 0;
#define PRESET_VOLUME_STEP 0.10f


static void handle_sigint(int sig) {
  (void)sig;
  g_running = 0;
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
    for (int i = 0; i < PERIOD_SIZE; ++i)
      buffer[i] *= preset_volume[2];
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
    for (int i = 0; i < BUFFER_FRAMES * 2; ++i)
      buffer[i] = (int16_t)((float)buffer[i] * preset_volume[2]);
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
    for (int i = 0; i < PERIOD_SIZE; ++i)
      buffer[i] *= preset_volume[2];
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
    for (int i = 0; i < buffer_size * CHANNELS; ++i)
      buffer[i] = (short)((float)buffer[i] * preset_volume[2]);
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

        // Advance mono fire synthesis once per frame and apply its gain once,
        // before copying the same centered signal to both stereo channels.
        double fire_sample = g_fire_enabled ? next_fire_sample(s) : 0.0;
        fire_sample *= preset_volume[1];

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

            noise_out *= preset_volume[0];
            tone_out *= preset_volume[0];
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

        output[i] = g_wind_enabled ? wind_soft_limit(stereo_left) * preset_volume[3] : 0.0f;

        if (i + 1 < samples)
            output[i + 1] = g_wind_enabled ? wind_soft_limit(stereo_right) * preset_volume[3] : 0.0f;
    }
}


/* Cave water-drop generator: replaces the former Earth/Rocks engine. */
#define cave_SR 48000
#define cave_PI 3.14159265358979323846f
#define cave_TWO_PI (2.0f * cave_PI)

/* Audio voices */
#define cave_MAX_DROP_VOICES 8
#define cave_MAX_BUBBLE_VOICES 32
#define cave_FDN 4
#define cave_MAX_DELAY 2300

/* Jos Stam Stable Fluids grid. N is the interior grid width/height. */
#define cave_FLUID_N 18
#define cave_FLUID_SIZE ((cave_FLUID_N + 2) * (cave_FLUID_N + 2))
#define cave_FLUID_ITER 8
#define cave_FLUID_STEP_SAMPLES 256

/* =========================================================
   ADJUSTABLE VARIABLES
   ========================================================= */

/* Drop timing */
static float cave_DROP_INTERVAL_MIN = 3.0f;
static float cave_DROP_INTERVAL_MAX = 5.0f;
static int cave_MIN_DROPS = 1;
static int cave_MAX_DROPS = 2;
static float cave_DOUBLE_DROP_MIN = 0.25f;
static float cave_DOUBLE_DROP_MAX = 0.75f;

/* Overall level */
static float cave_MASTER_VOLUME = 0.80f;
static float cave_DROP_VOLUME = 0.85f;

/* Stam-driven splash response: discrete, rounded water-contact pulses. */
static float cave_SPLASH_PULSE_LEVEL = 0.16f;
static float cave_SPLASH_RIPPLE_LEVEL = 0.075f;
static float cave_SPLASH_PULSE_ATTACK_MIN = 0.0025f;
static float cave_SPLASH_PULSE_ATTACK_MAX = 0.0060f;
static float cave_SPLASH_RIPPLE_DECAY_MIN = 0.045f;
static float cave_SPLASH_RIPPLE_DECAY_MAX = 0.105f;
static float cave_SPLASH_PULSE_FILTER_HZ = 900.0f;

/* Fluid simulation controls (Stam Stable Fluids) */
static float cave_FLUID_VISCOSITY = 0.00012f;
static float cave_FLUID_DENSITY_DIFFUSION = 0.00008f;
static float cave_FLUID_VELOCITY_DECAY = 0.9975f;
static float cave_FLUID_DENSITY_DECAY = 0.9940f;
static float cave_FLUID_IMPULSE = 5.0f;
static float cave_FLUID_AUDIO_GAIN = 0.80f;
static float cave_FLUID_RIPPLE_GAIN = 0.12f;

/* Van den Doel bubble population */
static float cave_BUBBLE_RADIUS_MIN = 0.0020f; /* 2 mm */
static float cave_BUBBLE_RADIUS_MAX = 0.0070f; /* 7 mm */
static float cave_BUBBLE_ALPHA = 1.5f;         /* amplitude scales with radius^alpha */
static float cave_BUBBLE_DEPTH_BETA = 5.0f;    /* larger = more weak/deep bubbles */
static float cave_BUBBLE_RISE_XI = 0.10f;      /* pitch rise, paper's drop-like range */
static float cave_BUBBLE_LEVEL = 0.065f;
static float cave_BUBBLE_ACTIVITY_RATE = 20.0f; /* bubble opportunities/sec during impact */
static float cave_BUBBLE_ACTIVITY_THRESHOLD = 0.0015f;
static float cave_BUBBLE_FREQUENCY_JITTER = 0.035f;
static float cave_BUBBLE_DEPTH_ATTENUATION = 0.65f;

/* Splash / surface ripple texture */
/* Keep the residual surface hiss barely audible; the splash itself is
   generated by the rounded Stam-driven pulse/ripple voices above. */
static float cave_SURFACE_NOISE_LEVEL = 0.0f;
static float cave_SURFACE_NOISE_CUTOFF = 850.0f;

/* Cave reverb */
static float cave_CAVE_DECAY_SECONDS = 8.5f;
static float cave_CAVE_DAMPING = 0.48f;
static float cave_REVERB_WET = 0.88f;
static float cave_REVERB_DRY = 0.18f;
static float cave_REVERB_INPUT = 0.20f;


/* =========================================================
   RANDOM
   ========================================================= */
static uint32_t cave_rng = 0xA5317B29u;
static uint32_t cave_random_u32(void)
{
    uint32_t x = cave_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    cave_rng = x;
    return x;
}
static float cave_randf(void) { return (cave_random_u32() & 0xFFFFFFu) / 16777215.0f; }
static float cave_random_range(float a, float b) { return a + cave_randf() * (b - a); }
static float cave_clampf(float x, float lo, float hi) { return fmaxf(lo, fminf(hi, x)); }
static float cave_noise_sample(void) { return cave_randf() * 2.0f - 1.0f; }
static float cave_lp_coeff(float cutoff)
{
    cutoff = cave_clampf(cutoff, 20.0f, cave_SR * 0.45f);
    return 1.0f - expf(-cave_TWO_PI * cutoff / cave_SR);
}

/* =========================================================
   STAM STABLE FLUIDS (2-D)

   Operator split: cave_diffuse -> cave_project -> cave_advect -> cave_project.
   Drop impacts add a radial velocity/density impulse. The
   evolving density and kinetic energy drive bubble creation
   and irregular, discrete surface-ripple contact events.
   ========================================================= */
typedef struct {
    float u[cave_FLUID_SIZE], v[cave_FLUID_SIZE];
    float u0[cave_FLUID_SIZE], v0[cave_FLUID_SIZE];
    float d[cave_FLUID_SIZE], d0[cave_FLUID_SIZE];
    float activity;
    float ripple;
} cave_Fluid;
static cave_Fluid cave_fluid;

#define cave_IX(i,j) ((i) + (cave_FLUID_N + 2) * (j))

static void cave_set_bnd(int b, float *x)
{
    int i;
    for (i = 1; i <= cave_FLUID_N; i++) {
        x[cave_IX(0,i)] = (b == 1) ? -x[cave_IX(1,i)] : x[cave_IX(1,i)];
        x[cave_IX(cave_FLUID_N+1,i)] = (b == 1) ? -x[cave_IX(cave_FLUID_N,i)] : x[cave_IX(cave_FLUID_N,i)];
        x[cave_IX(i,0)] = (b == 2) ? -x[cave_IX(i,1)] : x[cave_IX(i,1)];
        x[cave_IX(i,cave_FLUID_N+1)] = (b == 2) ? -x[cave_IX(i,cave_FLUID_N)] : x[cave_IX(i,cave_FLUID_N)];
    }
    x[cave_IX(0,0)] = 0.5f * (x[cave_IX(1,0)] + x[cave_IX(0,1)]);
    x[cave_IX(0,cave_FLUID_N+1)] = 0.5f * (x[cave_IX(1,cave_FLUID_N+1)] + x[cave_IX(0,cave_FLUID_N)]);
    x[cave_IX(cave_FLUID_N+1,0)] = 0.5f * (x[cave_IX(cave_FLUID_N,0)] + x[cave_IX(cave_FLUID_N+1,1)]);
    x[cave_IX(cave_FLUID_N+1,cave_FLUID_N+1)] = 0.5f * (x[cave_IX(cave_FLUID_N,cave_FLUID_N+1)] + x[cave_IX(cave_FLUID_N+1,cave_FLUID_N)]);
}

static void cave_lin_solve(int b, float *x, const float *x0, float a, float c)
{
    for (int k = 0; k < cave_FLUID_ITER; k++) {
        for (int j = 1; j <= cave_FLUID_N; j++) {
            for (int i = 1; i <= cave_FLUID_N; i++) {
                x[cave_IX(i,j)] = (x0[cave_IX(i,j)] + a * (
                    x[cave_IX(i-1,j)] + x[cave_IX(i+1,j)] +
                    x[cave_IX(i,j-1)] + x[cave_IX(i,j+1)])) / c;
            }
        }
        cave_set_bnd(b, x);
    }
}

static void cave_diffuse(int b, float *x, const float *x0, float diff, float dt)
{
    float a = dt * diff * cave_FLUID_N * cave_FLUID_N;
    cave_lin_solve(b, x, x0, a, 1.0f + 4.0f * a);
}

static void cave_project(float *u, float *v, float *p, float *div)
{
    for (int j = 1; j <= cave_FLUID_N; j++) {
        for (int i = 1; i <= cave_FLUID_N; i++) {
            div[cave_IX(i,j)] = -0.5f * (
                u[cave_IX(i+1,j)] - u[cave_IX(i-1,j)] +
                v[cave_IX(i,j+1)] - v[cave_IX(i,j-1)]) / cave_FLUID_N;
            p[cave_IX(i,j)] = 0.0f;
        }
    }
    cave_set_bnd(0, div); cave_set_bnd(0, p);
    cave_lin_solve(0, p, div, 1.0f, 4.0f);
    for (int j = 1; j <= cave_FLUID_N; j++) {
        for (int i = 1; i <= cave_FLUID_N; i++) {
            u[cave_IX(i,j)] -= 0.5f * cave_FLUID_N * (p[cave_IX(i+1,j)] - p[cave_IX(i-1,j)]);
            v[cave_IX(i,j)] -= 0.5f * cave_FLUID_N * (p[cave_IX(i,j+1)] - p[cave_IX(i,j-1)]);
        }
    }
    cave_set_bnd(1, u); cave_set_bnd(2, v);
}

static void cave_advect(int b, float *d, const float *d0,
                   const float *u, const float *v, float dt)
{
    float dt0 = dt * cave_FLUID_N;
    for (int j = 1; j <= cave_FLUID_N; j++) {
        for (int i = 1; i <= cave_FLUID_N; i++) {
            float x = i - dt0 * u[cave_IX(i,j)];
            float y = j - dt0 * v[cave_IX(i,j)];
            x = cave_clampf(x, 0.5f, cave_FLUID_N + 0.5f);
            y = cave_clampf(y, 0.5f, cave_FLUID_N + 0.5f);
            int i0 = (int)x, i1 = i0 + 1;
            int j0 = (int)y, j1 = j0 + 1;
            float s1 = x - i0, s0 = 1.0f - s1;
            float t1 = y - j0, t0 = 1.0f - t1;
            d[cave_IX(i,j)] = s0 * (t0 * d0[cave_IX(i0,j0)] + t1 * d0[cave_IX(i0,j1)]) +
                         s1 * (t0 * d0[cave_IX(i1,j0)] + t1 * d0[cave_IX(i1,j1)]);
        }
    }
    cave_set_bnd(b, d);
}

static void cave_fluid_add_drop(float strength)
{
    const float cx = 0.5f * (cave_FLUID_N + 1);
    const float cy = 0.5f * (cave_FLUID_N + 1);
    for (int j = 1; j <= cave_FLUID_N; j++) {
        for (int i = 1; i <= cave_FLUID_N; i++) {
            float dx = i - cx, dy = j - cy;
            float r2 = dx*dx + dy*dy;
            float w = expf(-r2 / 7.0f);
            float invr = 1.0f / (sqrtf(r2) + 0.7f);
            /* Tangential impulse survives the incompressible projection. */
            cave_fluid.u[cave_IX(i,j)] += -dy * invr * strength * w;
            cave_fluid.v[cave_IX(i,j)] +=  dx * invr * strength * w;
            cave_fluid.d[cave_IX(i,j)] += strength * 0.10f * w;
        }
    }
}

static void cave_fluid_step(void)
{
    const float dt = (float)cave_FLUID_STEP_SAMPLES / cave_SR;
    float visc = fmaxf(0.0f, cave_FLUID_VISCOSITY);
    float diff = fmaxf(0.0f, cave_FLUID_DENSITY_DIFFUSION);

    cave_diffuse(1, cave_fluid.u0, cave_fluid.u, visc, dt);
    cave_diffuse(2, cave_fluid.v0, cave_fluid.v, visc, dt);
    cave_project(cave_fluid.u0, cave_fluid.v0, cave_fluid.u, cave_fluid.v);
    cave_advect(1, cave_fluid.u, cave_fluid.u0, cave_fluid.u0, cave_fluid.v0, dt);
    cave_advect(2, cave_fluid.v, cave_fluid.v0, cave_fluid.u0, cave_fluid.v0, dt);
    cave_project(cave_fluid.u, cave_fluid.v, cave_fluid.u0, cave_fluid.v0);

    cave_diffuse(0, cave_fluid.d0, cave_fluid.d, diff, dt);
    cave_advect(0, cave_fluid.d, cave_fluid.d0, cave_fluid.u, cave_fluid.v, dt);

    float energy = 0.0f, density = 0.0f;
    for (int j = 1; j <= cave_FLUID_N; j++) {
        for (int i = 1; i <= cave_FLUID_N; i++) {
            int q = cave_IX(i,j);
            cave_fluid.u[q] *= cave_FLUID_VELOCITY_DECAY;
            cave_fluid.v[q] *= cave_FLUID_VELOCITY_DECAY;
            cave_fluid.d[q] *= cave_FLUID_DENSITY_DECAY;
            energy += cave_fluid.u[q]*cave_fluid.u[q] + cave_fluid.v[q]*cave_fluid.v[q];
            density += cave_fluid.d[q];
        }
    }
    cave_fluid.activity = energy / (cave_FLUID_N * cave_FLUID_N);
    cave_fluid.ripple = density / (cave_FLUID_N * cave_FLUID_N);
}

/* =========================================================
   VAN DEN DOEL BUBBLE MODEL

   Individual bubble impulse response:
     a * sin(2*pi*f(t)*t) * exp(-d*t)
   f ~= 3/r (r in metres), d = .043*f + .0014*f^(3/2).
   Rising cave_bubbles use f(t)=f0*(1 + xi*d*t).
   Amplitude is depth-attenuated and scales approximately r^1.5.
   ========================================================= */
typedef struct {
    int active;
    float age, delay, radius, f0, damping, phase, amplitude, xi;
    float depth;
} cave_BubbleVoice;
static cave_BubbleVoice cave_bubbles[cave_MAX_BUBBLE_VOICES];
static float cave_bubble_mix_lp;

static void cave_spawn_bubble(float activity)
{
    int slot = -1;
    for (int i = 0; i < cave_MAX_BUBBLE_VOICES; i++) {
        if (!cave_bubbles[i].active) { slot = i; break; }
    }
    if (slot < 0) return;

    cave_BubbleVoice *b = &cave_bubbles[slot];
    memset(b, 0, sizeof(*b));
    b->active = 1;
    b->delay = cave_random_range(0.0f, 0.085f);
    b->radius = cave_random_range(cave_BUBBLE_RADIUS_MIN, cave_BUBBLE_RADIUS_MAX);
    b->f0 = 3.0f / b->radius;
    b->f0 *= cave_random_range(1.0f - cave_BUBBLE_FREQUENCY_JITTER,
                          1.0f + cave_BUBBLE_FREQUENCY_JITTER);
    b->f0 = cave_clampf(b->f0, 150.0f, 3800.0f);
    b->damping = 0.043f * b->f0 + 0.0014f * powf(b->f0, 1.5f);
    b->depth = powf(fmaxf(0.0001f, cave_randf()), cave_BUBBLE_DEPTH_BETA);
    b->xi = (b->depth > 0.25f) ? cave_BUBBLE_RISE_XI : 0.0f;
    b->phase = cave_random_range(0.0f, cave_TWO_PI);

    /* Eq. 4's r^1.5 scaling, with a normalized depth/excitation factor. */
    float radius_scale = powf(b->radius / 0.004f, cave_BUBBLE_ALPHA);
    float energy_scale = cave_clampf(sqrtf(activity / 0.012f), 0.18f, 1.8f);
    float depth_gain = (1.0f - cave_BUBBLE_DEPTH_ATTENUATION) * 0.18f +
                       cave_BUBBLE_DEPTH_ATTENUATION * b->depth;
    b->amplitude = cave_BUBBLE_LEVEL * radius_scale * energy_scale * depth_gain;
}

static float cave_process_bubbles(void)
{
    float out = 0.0f;
    for (int i = 0; i < cave_MAX_BUBBLE_VOICES; i++) {
        cave_BubbleVoice *b = &cave_bubbles[i];
        if (!b->active) continue;
        if (b->delay > 0.0f) {
            b->delay -= 1.0f / cave_SR;
            continue;
        }
        float t = b->age;
        float envelope = expf(-b->damping * t);
        if (envelope < 0.00008f) { b->active = 0; continue; }
        float f = b->f0 * (1.0f + b->xi * b->damping * t);
        f = cave_clampf(f, 120.0f, 4200.0f);
        b->phase += cave_TWO_PI * f / cave_SR;
        if (b->phase >= cave_TWO_PI) b->phase -= cave_TWO_PI;
        out += b->amplitude * envelope * sinf(b->phase);
        b->age += 1.0f / cave_SR;
    }
    {
        const float smooth = cave_lp_coeff(3600.0f);
        cave_bubble_mix_lp += smooth * (out - cave_bubble_mix_lp);
    }
    return cave_bubble_mix_lp;
}

/* =========================================================
   DROP EVENT / IMPACT TRANSIENT
   ========================================================= */
#define cave_MAX_SPLASH_PULSES 12
typedef struct {
    float delay;
    float attack;
    float decay;
    float amplitude;
} cave_SplashPulse;

typedef struct {
    int active;
    float age, duration, size;
    float pulse_lp;
    float pulse_coeff;
    float pan;
    int pulse_count;
    cave_SplashPulse pulses[cave_MAX_SPLASH_PULSES];
} cave_DropVoice;
static cave_DropVoice cave_drop_voices[cave_MAX_DROP_VOICES];

/* Rounded difference-of-exponentials wavelets: no periodic carrier and
   no broadband noise bed. Irregular pulse timing represents small sheets
   and droplets moving outward over the water surface. */
static float cave_splash_wavelet(float t, float attack, float decay)
{
    if (t < 0.0f) return 0.0f;
    float a = expf(-t / attack);
    float d = expf(-t / decay);
    float peak_t = (attack * decay / (decay - attack)) * logf(decay / attack);
    float peak = expf(-peak_t / decay) - expf(-peak_t / attack);
    if (peak < 1.0e-6f) peak = 1.0f;
    return (d - a) / peak;
}

static void cave_create_drop(void)
{
    int slot = -1;
    for (int i = 0; i < cave_MAX_DROP_VOICES; i++)
        if (!cave_drop_voices[i].active) { slot = i; break; }
    if (slot < 0) return;

    cave_DropVoice *v = &cave_drop_voices[slot];
    memset(v, 0, sizeof(*v));
    v->active = 1;
    v->size = cave_random_range(0.75f, 1.30f);
    v->duration = 0.72f;
    v->pulse_coeff = cave_lp_coeff(cave_SPLASH_PULSE_FILTER_HZ *
                                    cave_random_range(0.8f, 1.2f));
    v->pan = cave_random_range(-0.35f, 0.35f);

    /* Jos Stam velocity/density impulse excites the simulated fluid field. */
    cave_fluid_add_drop(cave_FLUID_IMPULSE * v->size);

    /* One soft plop followed by uneven, progressively quieter ripplelets. */
    v->pulse_count = 8 + (int)(cave_randf() * 4.0f);
    for (int k = 0; k < v->pulse_count; ++k) {
        cave_SplashPulse *p = &v->pulses[k];
        if (k == 0) {
            p->delay = 0.0f;
            p->attack = cave_random_range(0.0035f, 0.0060f);
            p->decay = cave_random_range(0.030f, 0.046f);
            p->amplitude = cave_SPLASH_PULSE_LEVEL;
        } else {
            float spread = (float)k / (float)(v->pulse_count - 1);
            p->delay = 0.010f + spread * cave_random_range(0.095f, 0.19f)
                       + cave_random_range(0.0f, 0.012f);
            p->attack = cave_random_range(cave_SPLASH_PULSE_ATTACK_MIN,
                                          cave_SPLASH_PULSE_ATTACK_MAX);
            p->decay = cave_random_range(cave_SPLASH_RIPPLE_DECAY_MIN,
                                         cave_SPLASH_RIPPLE_DECAY_MAX);
            p->amplitude = cave_SPLASH_RIPPLE_LEVEL *
                           (1.0f - 0.68f * spread) *
                           cave_random_range(0.45f, 1.15f);
        }
    }

    /* Van den Doel bubble voices remain a separate, sparse underwater layer. */
    int initial_bubbles = 1 + (int)(cave_randf() * 3.0f);
    for (int i = 0; i < initial_bubbles; i++)
        cave_spawn_bubble(0.010f * v->size * cave_random_range(0.55f, 1.2f));
}

static float cave_process_drop_impacts(void)
{
    float out = 0.0f;
    for (int i = 0; i < cave_MAX_DROP_VOICES; i++) {
        cave_DropVoice *v = &cave_drop_voices[i];
        if (!v->active) continue;
        if (v->age >= v->duration) { v->active = 0; continue; }

        float sample = 0.0f;
        for (int k = 0; k < v->pulse_count; ++k) {
            cave_SplashPulse *p = &v->pulses[k];
            float local_t = v->age - p->delay;
            if (local_t >= 0.0f)
                sample += p->amplitude * cave_splash_wavelet(local_t, p->attack, p->decay);
        }
        v->pulse_lp += v->pulse_coeff * (sample - v->pulse_lp);
        out += v->pulse_lp * v->size;
        v->age += 1.0f / cave_SR;
    }
    return out;
}

/* =========================================================
   FLUID-DRIVEN WATER SURFACE TEXTURE / BUBBLE BIRTHS
   ========================================================= */
static float cave_surface_lp, cave_surface_lp2, cave_surface_hp, cave_surface_env;

static void cave_fluid_audio_control(void)
{
    cave_fluid_step();
    float activity = cave_fluid.activity;
    float density = cave_fluid.ripple;
    float combined = activity + density * 0.015f;

    /* Poisson-like bubble birth process, with rate proportional to
       the simulated flow energy. */
    float rate = 0.0f;
    if (combined > cave_BUBBLE_ACTIVITY_THRESHOLD) {
        float normalized = cave_clampf((combined - cave_BUBBLE_ACTIVITY_THRESHOLD) / 0.018f, 0.0f, 1.0f);
        rate = cave_BUBBLE_ACTIVITY_RATE * normalized;
    }
    float control_dt = (float)cave_FLUID_STEP_SAMPLES / cave_SR;
    float birth_probability = 1.0f - expf(-rate * control_dt);
    if (cave_randf() < birth_probability)
        cave_spawn_bubble(fmaxf(activity, 0.001f));

    cave_surface_env = cave_clampf(cave_surface_env + density * cave_FLUID_RIPPLE_GAIN + activity * 0.35f, 0.0f, 1.0f);
    cave_surface_env *= 0.94f;
}

static float cave_process_surface_texture(void)
{
    float n = cave_noise_sample();
    /* Two gentle low-pass stages remove the fizzy edge from residual
       surface texture. This is only a quiet background detail, not the
       main splash sound. */
    float a = cave_lp_coeff(cave_SURFACE_NOISE_CUTOFF);
    float a2 = cave_lp_coeff(520.0f);
    cave_surface_lp += a * (n - cave_surface_lp);
    cave_surface_lp2 += a2 * (cave_surface_lp - cave_surface_lp2);
    cave_surface_hp += cave_lp_coeff(180.0f) * (n - cave_surface_hp);
    float band = cave_surface_lp2 - cave_surface_hp;
    return band * cave_surface_env * cave_SURFACE_NOISE_LEVEL * cave_FLUID_AUDIO_GAIN;
}

/* =========================================================
   CAVE cave_FDN REVERB
   ========================================================= */
static const int cave_delay_lengths[cave_FDN] = {1493, 1601, 1867, 2137};
typedef struct {
    float buffer[cave_FDN][cave_MAX_DELAY];
    float damping[cave_FDN];
    float feedback[cave_FDN];
    int position[cave_FDN];
} cave_CaveReverb;
static cave_CaveReverb cave_cave;

static void cave_init_reverb(void)
{
    memset(&cave_cave, 0, sizeof(cave_cave));
    for (int i = 0; i < cave_FDN; i++) {
        float delay_time = (float)cave_delay_lengths[i] / cave_SR;
        cave_cave.feedback[i] = powf(10.0f, -3.0f * delay_time / cave_CAVE_DECAY_SECONDS);
    }
}

static void cave_process_reverb(float input, float *left, float *right)
{
    float delayed[cave_FDN], sum = 0.0f;
    const float ls[4] = {1.0f, 1.0f, -1.0f, -1.0f};
    const float rs[4] = {1.0f, -1.0f, 1.0f, -1.0f};
    float l = 0.0f, r = 0.0f;
    for (int i = 0; i < cave_FDN; i++) {
        delayed[i] = cave_cave.buffer[i][cave_cave.position[i]];
        sum += delayed[i];
    }
    for (int i = 0; i < cave_FDN; i++) {
        float mixed = 0.5f * sum - delayed[i];
        cave_cave.damping[i] += (1.0f - cave_CAVE_DAMPING) * (mixed - cave_cave.damping[i]);
        cave_cave.buffer[i][cave_cave.position[i]] = input * cave_REVERB_INPUT +
                                           cave_cave.damping[i] * cave_cave.feedback[i];
        l += delayed[i] * ls[i];
        r += delayed[i] * rs[i];
        if (++cave_cave.position[i] >= cave_delay_lengths[i]) cave_cave.position[i] = 0;
    }
    *left = l * 0.25f;
    *right = r * 0.25f;
}

/* =========================================================
   SCHEDULER
   ========================================================= */
static int cave_samples_until_drop;
static int cave_second_pending;
static int cave_second_delay;
static void cave_schedule_next(void)
{
    cave_samples_until_drop = (int)(cave_random_range(cave_DROP_INTERVAL_MIN, cave_DROP_INTERVAL_MAX) * cave_SR);
}
static void cave_update_scheduler(void)
{
    if (cave_samples_until_drop > 0 && --cave_samples_until_drop == 0) {
        cave_create_drop();
        int count = cave_MIN_DROPS + (int)(cave_randf() * (cave_MAX_DROPS - cave_MIN_DROPS + 1));
        if (count > 1) {
            cave_second_pending = 1;
            cave_second_delay = (int)(cave_random_range(cave_DOUBLE_DROP_MIN, cave_DOUBLE_DROP_MAX) * cave_SR);
        }
        cave_schedule_next();
    }
    if (cave_second_pending && --cave_second_delay <= 0) {
        cave_create_drop();
        cave_second_pending = 0;
    }
}

/* =========================================================
   SDL AUDIO CALLBACK
   ========================================================= */
static int cave_fluid_sample_counter;
static float cave_output_lp_l, cave_output_lp_r;
static void cave_audio_callback(void *userdata, Uint8 *stream, int length)
{
    (void)userdata;
    float *samples = (float *)stream;
    int frames = length / (int)(sizeof(float) * 2);

    for (int frame = 0; frame < frames; frame++) {
        cave_update_scheduler();

        if (++cave_fluid_sample_counter >= cave_FLUID_STEP_SAMPLES) {
            cave_fluid_sample_counter = 0;
            cave_fluid_audio_control();
        }

        float dry = cave_process_drop_impacts();
        dry += cave_process_bubbles();
        dry += cave_process_surface_texture();
        dry *= cave_DROP_VOLUME;

        float wet_l = 0.0f, wet_r = 0.0f;
        cave_process_reverb(dry, &wet_l, &wet_r);
        float left = dry * cave_REVERB_DRY + wet_l * cave_REVERB_WET;
        float right = dry * cave_REVERB_DRY + wet_r * cave_REVERB_WET;
        left = tanhf(left * 1.15f) * cave_MASTER_VOLUME;
        right = tanhf(right * 1.15f) * cave_MASTER_VOLUME;
        {
            const float smooth = cave_lp_coeff(6800.0f);
            cave_output_lp_l += smooth * (left - cave_output_lp_l);
            cave_output_lp_r += smooth * (right - cave_output_lp_r);
        }
        samples[frame * 2] = g_cave_enabled ? cave_output_lp_l * preset_volume[4] : 0.0f;
        samples[frame * 2 + 1] = g_cave_enabled ? cave_output_lp_r * preset_volume[4] : 0.0f;
    }
}


/* =========================================================
   BAMBOO CHIMES ENGINE — PhISEM stochastic modal bamboo model.
   Random collision events feed a decaying noise-energy stream; three
   tube modes are re-tuned at each collision, following Csound's
   reference PhISEM bamboo implementation.
   ========================================================= */
#define BCHIME_SAMPLE_RATE 48000
#define BCHIME_PI 3.14159265358979323846
#define BCHIME_MAX_VOICES 24

/* Bamboo chime controls. Each hit receives its own random pitch multiplier
   between BAMBOO_PITCH_MIN and BAMBOO_PITCH_MAX. */
#define BAMBOO_PITCH      1.00  /* Overall pitch control */
#define BAMBOO_PITCH_MIN  1.50  /* Lowest random pitch multiplier per hit */
#define BAMBOO_PITCH_MAX  2.70  /* Highest random pitch multiplier per hit */
#define BAMBOO_TEMPO      1.00  /* 0.50 = slower, 1.00 = original, 2.00 = faster */
#define BAMBOO_HOLLOWNESS 0.00  /* 0.0 = original texture only, 1.0 = deep wood cavity, 2.0 = very deep/hollow */

typedef struct {
    int active;
    double age, duration;
    /* PhISEM state: slowly decaying system energy and the energy of the
       stochastic collision/noise stream. */
    double shake_energy, snd_level;
    double system_decay, sound_decay;
    double collision_probability;
    double gain;
    /* Three independently tuned tube modes, with coefficients re-randomized
       on every collision event. */
    double base_freq, freq0, freq1, freq2;
    double coeff00, coeff01, coeff10, coeff11, coeff20, coeff21;
    double out00, out01, out10, out11, out20, out21;
    /* Independent low-mid cavity resonator; original three modes remain intact. */
    double cavity_freq, cavity_coeff0, cavity_coeff1;
    double cavity_out0, cavity_out1;
    double pan, amplitude;
    /* Very short broadband contact transient for the sharp bamboo/glass-like clack. */
    double click_level, click_lp;
} BChimeVoice;

static BChimeVoice bchime_voices[BCHIME_MAX_VOICES];
/* Bamboo-only stereo room reverb. */
#define BCHIME_ROOM_SIZE 32768u
#define BCHIME_ROOM_MASK (BCHIME_ROOM_SIZE - 1u)
#define BCHIME_REVERB_MIX 0.27
#define BCHIME_REVERB_FEEDBACK 0.62
#define BCHIME_REVERB_DAMP 0.10
static float bchime_room_l[BCHIME_ROOM_SIZE], bchime_room_r[BCHIME_ROOM_SIZE];
static double bchime_room_damp_l = 0.0, bchime_room_damp_r = 0.0;
static unsigned bchime_room_pos = 0;
static uint32_t bchime_rng_state = 0x91e10da5u;
static double bchime_master_volume = 0.72;

static double bchime_rnd(void) {
    bchime_rng_state ^= bchime_rng_state << 13;
    bchime_rng_state ^= bchime_rng_state >> 17;
    bchime_rng_state ^= bchime_rng_state << 5;
    return (double)(bchime_rng_state & 0x00ffffffu) / 8388608.0 - 1.0;
}
static double bchime_urand(void) { return 0.5 * (bchime_rnd() + 1.0); }

static double bchime_rand_signed(void) {
    return bchime_rnd();
}

static double bchime_rand_freq(double center, double spread) {
    return center * (1.0 + spread * bchime_rand_signed());
}

static void bchime_set_mode_coeffs(BChimeVoice *v) {
    /* A struck bamboo tube has a few strong, separated cavity modes.
       The inharmonic spacing helps it sound like a hollow tube rather
       than a clean harmonic bell; collisions perturb them slightly. */
    /* Keep each tube in a delicate mid/high register.  Small collision
       detuning gives individual hits character without occasional deep dips. */
    v->freq0 = bchime_rand_freq(v->base_freq, 0.035);
    v->freq1 = bchime_rand_freq(v->base_freq * 2.35, 0.035);
    v->freq2 = bchime_rand_freq(v->base_freq * 3.70, 0.035);

    /* Keep the original three-mode resonators exactly at their baseline
       damping. The adjustable hollow body is a separate resonator below. */
    const double r = 0.9978 + 0.0007 * 0.05; /* exact uploaded-source baseline */
    v->coeff01 = r * r;
    v->coeff00 = -2.0 * r * cos(2.0 * BCHIME_PI * v->freq0 /
                                BCHIME_SAMPLE_RATE);
    v->coeff11 = r * r;
    v->coeff10 = -2.0 * r * cos(2.0 * BCHIME_PI * v->freq1 /
                                BCHIME_SAMPLE_RATE);
    v->coeff21 = r * r;
    v->coeff20 = -2.0 * r * cos(2.0 * BCHIME_PI * v->freq2 /
                                BCHIME_SAMPLE_RATE);

    /* A low-mid air-column/body mode supplies the hollow wooden cavity.
       It is mixed separately, so the original bamboo attack and modes are
       not retuned or replaced. */
    v->cavity_freq = bchime_rand_freq(v->base_freq * 0.34, 0.045);
    const double cavity_r = 0.9972;
    v->cavity_coeff1 = cavity_r * cavity_r;
    v->cavity_coeff0 = -2.0 * cavity_r *
        cos(2.0 * BCHIME_PI * v->cavity_freq / BCHIME_SAMPLE_RATE);
}
 
static void bchime_start_hit(BChimeVoice *v) {
    memset(v, 0, sizeof(*v));
    v->active = 1;
    v->duration = 0.75 + 0.70 * bchime_urand();
    /* Restrained strike-to-strike level variation: soft, consistent hits. */
    v->amplitude = 0.86 + 0.14 * bchime_urand();
    v->pan = -0.85 + 1.70 * bchime_urand();

    /* Slightly different tube lengths, kept above the range that sounded deep. */
    double random_pitch = BAMBOO_PITCH_MIN +
        (BAMBOO_PITCH_MAX - BAMBOO_PITCH_MIN) * bchime_urand();
    v->base_freq = (650.0 + 150.0 * bchime_urand()) *
                   random_pitch * BAMBOO_PITCH;

    /* Reference PhISEM initializes shake energy at amp * MAX_SHAKE * 0.1
       (MAX_SHAKE = 2000); this uses a comparable normalized energy. */
    v->shake_energy = 165.0 + 20.0 * bchime_urand();
    v->snd_level = 0.0;
    v->system_decay = 0.99990;
    v->sound_decay = 0.9500;

    /* Original PhISEM bamboo uses 1.25 collision opportunities per
       1024 samples. Retain that stochastic event density. */
    v->collision_probability = 1.25 / 1024.0;
    v->gain = 0.46 + 0.06 * bchime_urand();

    bchime_set_mode_coeffs(v);
}

static void bchime_trigger_voice(void) {
    for (int i = 0; i < BCHIME_MAX_VOICES; ++i) {
        if (!bchime_voices[i].active) {
            bchime_start_hit(&bchime_voices[i]);
            return;
        }
    }
    /* All voices busy: drop this hit rather than interrupt a tail. */
}

static double bchime_voice_sample(BChimeVoice *v) {
    if (!v->active) return 0.0;

    /* PhISEM stochastic collision process. A collision adds energy to the
       sound stream and re-randomizes the tube's modal frequencies. */
    v->shake_energy *= v->system_decay;
    if (bchime_urand() < v->collision_probability) {
        v->snd_level += v->gain * v->shake_energy;
        /* A tiny, fast contact transient gives the strike a crisp, almost
           glass-like edge without replacing the woody tube resonances. */
        v->click_level += v->gain * v->shake_energy * 0.34;
        if (v->click_level > 115.0) v->click_level = 115.0;
        bchime_set_mode_coeffs(v);
    }

    /* Random excitation continues while the accumulated collision energy
       decays. This is deliberately not a one-shot filtered-noise thump. */
    double excitation = v->snd_level * bchime_rand_signed();
    v->snd_level *= v->sound_decay;

    /* Three second-order resonators, following the recurrence used by
       Csound's reference PhISEM bamboo opcode. */
    double in0 = excitation;
    in0 -= v->out00 * v->coeff00;
    in0 -= v->out01 * v->coeff01;
    v->out01 = v->out00;
    v->out00 = in0;

    double in1 = excitation;
    in1 -= v->out10 * v->coeff10;
    in1 -= v->out11 * v->coeff11;
    v->out11 = v->out10;
    v->out10 = in1;

    double in2 = excitation;
    in2 -= v->out20 * v->coeff20;
    in2 -= v->out21 * v->coeff21;
    v->out21 = v->out20;
    v->out20 = in2;

    /* Separate cavity resonator: same stochastic impact energy, lower
       frequency than the tube modes, with a soft, rounded wood-body decay. */
    double cavity_in = excitation;
    cavity_in -= v->cavity_out0 * v->cavity_coeff0;
    cavity_in -= v->cavity_out1 * v->cavity_coeff1;
    v->cavity_out1 = v->cavity_out0;
    v->cavity_out0 = cavity_in;

    /* Keep the fundamental mode fixed for the woody body. The hollow-
       ness control changes only the two upper cavity modes, so increasing
       it emphasizes the tube's hollow interior without making the sharp
       contact transient louder or removing the wooden strike. */
    /* Freeze the uploaded source's original upper-mode balance (its
       original BAMBOO_HOLLOWNESS setting was 0.05). The new control only
       changes the independent low-mid cavity layer below. */
    const double upper_cavity = 0.35 + 0.65 * 0.05;
    const double low_mode_level = 0.70;
    double modal = v->gain * (v->out01 * low_mode_level +
                              v->out11 * (1.22 * upper_cavity) +
                              v->out21 * (0.72 * upper_cavity));

    /* Match the reference PhISEM bamboo output: sum the three resonator
       outputs directly, then apply the model's output calibration. */
    double shaped = modal * 0.00040;

    /* Add the cavity as a controllable layer, not a replacement for the
       original PhISEM texture. 0 = fully dry/original; 1 = clearly hollow;
       2 = pronounced deep wooden tube resonance. */
    const double cavity_amount = fmin(2.0, fmax(0.0, BAMBOO_HOLLOWNESS));
    shaped += v->cavity_out1 * (0.00040 * 0.48 * cavity_amount);

    /* High-passed noise is used only as a millisecond-scale contact sound.
       Its fast decay leaves the hollow resonator/reverb tail untouched. */
    double contact_noise = bchime_rand_signed();
    v->click_lp += 0.22 * (contact_noise - v->click_lp);
    double contact_high = contact_noise - v->click_lp;
    shaped += contact_high * v->click_level * 0.000055;
    v->click_level *= 0.9925; /* roughly 2.8 ms transient decay */

    v->age += 1.0 / BCHIME_SAMPLE_RATE;
    if (v->age >= v->duration) v->active = 0;

    /* Natural end-of-event fade only; no extra low-pass or dulling envelope. */
    double fade = fmin(1.0, fmax(0.0, (v->duration - v->age) / 0.035));
    return shaped * v->amplitude * fade;
}

/* Twelve independent bamboo streams share the voice pool.  Each stream
   schedules its own strikes, so several differently tuned hits ring at once. */
#define BCHIME_CURTAIN_VOICES 3
#define BCHIME_CURTAIN_DURATION 1.00
#define BCHIME_CURTAIN_GAIN 0.435
#define BCHIME_MIX_HEADROOM 0.445
#define BCHIME_LAYERS 2
/* Slower curtain: each of the 12 streams waits roughly twice as long
   between strikes, while retaining the same overlapping PhISEM tone. */
#define BCHIME_LAYER_INTERVAL_MIN 0.926
#define BCHIME_LAYER_INTERVAL_SPAN 1.2
static int bchime_layer_until[BCHIME_LAYERS];
static int bchime_was_enabled = 0;

static void bchime_spawn(void) {
    for (int k = 0; k < BCHIME_MAX_VOICES; ++k) {
        if (!bchime_voices[k].active) {
            bchime_start_hit(&bchime_voices[k]);
            bchime_voices[k].amplitude *= 0.70 + 0.45 * bchime_urand();
            return;
        }
    }
}

static void bchime_audio_callback(void *userdata, Uint8 *stream, int len) {
    (void)userdata;
    float *dst = (float *)stream;
    int frames = len / (int)(sizeof(float) * 2);
    for (int i = 0; i < frames; ++i) {
        if (g_bamboo_enabled) {
            if (!bchime_was_enabled) {
                /* Randomize the starting phase so the twelve streams do not
                   all strike together; after that, each runs independently. */
                for (int layer = 0; layer < BCHIME_LAYERS; ++layer) {
                    bchime_layer_until[layer] = (int)(
                        BCHIME_SAMPLE_RATE * bchime_urand());
                }
                bchime_was_enabled = 1;
            }

            /* Twelve independent streams create overlapping strikes. Each hit now
               decays quickly, so overlap comes from timing rather than long ringing tails. */
            for (int layer = 0; layer < BCHIME_LAYERS; ++layer) {
                if (bchime_layer_until[layer] <= 0) {
                    bchime_spawn();
                    double interval = (BCHIME_LAYER_INTERVAL_MIN +
                        BCHIME_LAYER_INTERVAL_SPAN * bchime_urand()) /
                        fmax(BAMBOO_TEMPO, 0.10);
                    bchime_layer_until[layer] = (int)(
                        BCHIME_SAMPLE_RATE * interval);
                }
                --bchime_layer_until[layer];
            }
        } else {
            if (bchime_was_enabled) {
                memset(bchime_layer_until, 0, sizeof(bchime_layer_until));
                memset(bchime_voices, 0, sizeof(bchime_voices));
                memset(bchime_room_l, 0, sizeof(bchime_room_l));
                memset(bchime_room_r, 0, sizeof(bchime_room_r));
                bchime_room_damp_l = bchime_room_damp_r = 0.0;
            }
            bchime_was_enabled = 0;
        }
        double l = 0.0, r = 0.0;
        for (int k = 0; k < BCHIME_MAX_VOICES; ++k) {
            BChimeVoice *v = &bchime_voices[k];
            if (!v->active) continue;
            double sample = bchime_voice_sample(v);
            l += sample * sqrt(0.5 * (1.0 - v->pan));
            r += sample * sqrt(0.5 * (1.0 + v->pan));
        }
        /* Subtle room reflections add a little air without turning knocks into ringing notes. */
        double wet_l = 0.45 * bchime_room_l[(bchime_room_pos - 1493u) & BCHIME_ROOM_MASK]
                     + 0.30 * bchime_room_r[(bchime_room_pos - 3253u) & BCHIME_ROOM_MASK]
                     + 0.25 * bchime_room_l[(bchime_room_pos - 5279u) & BCHIME_ROOM_MASK];
        double wet_r = 0.45 * bchime_room_r[(bchime_room_pos - 1871u) & BCHIME_ROOM_MASK]
                     + 0.30 * bchime_room_l[(bchime_room_pos - 3761u) & BCHIME_ROOM_MASK]
                     + 0.25 * bchime_room_r[(bchime_room_pos - 6047u) & BCHIME_ROOM_MASK];
        bchime_room_damp_l += BCHIME_REVERB_DAMP * (wet_l - bchime_room_damp_l);
        bchime_room_damp_r += BCHIME_REVERB_DAMP * (wet_r - bchime_room_damp_r);
        bchime_room_l[bchime_room_pos] = (float)(l + BCHIME_REVERB_FEEDBACK *
            (0.75 * bchime_room_damp_l + 0.25 * bchime_room_damp_r));
        bchime_room_r[bchime_room_pos] = (float)(r + BCHIME_REVERB_FEEDBACK *
            (0.75 * bchime_room_damp_r + 0.25 * bchime_room_damp_l));
        l += BCHIME_REVERB_MIX * wet_l;
        r += BCHIME_REVERB_MIX * wet_r;
        bchime_room_pos = (bchime_room_pos + 1u) & BCHIME_ROOM_MASK;

        /* Sum every active voice before limiting; never select one voice. */
        double mix_gain = BCHIME_CURTAIN_GAIN * 2.0 * BCHIME_MIX_HEADROOM;
        l = tanh(l * mix_gain) * bchime_master_volume * 1.45;
        r = tanh(r * mix_gain) * bchime_master_volume * 1.45;
        if (!g_bamboo_enabled) l = r = 0.0;
        dst[i * 2] = (float)l * preset_volume[5];
        dst[i * 2 + 1] = (float)r * preset_volume[5];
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
            wet_left * bird_MASTER_VOLUME * preset_volume[6];

        output[i * 2 + 1] =
            wet_right * bird_MASTER_VOLUME * preset_volume[6];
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
#define leaf_MAX_DROPS 64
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

        output[i * 2] = wet_left * preset_volume[7];
        output[i * 2 + 1] = wet_right * preset_volume[7];
    }
}




/* Integrated night cricket engine from crickets.c. */


#define cricket_SAMPLE_RATE 44100
#define NUM_CRICKETS 12
#define cricket_PI 3.14159265358979323846f

// ==========================================
// CRICKET PARAMETERS
// ==========================================

// Cricket frequency
#define FREQ_MIN 1900.0f
#define FREQ_MAX 2600.0f

// Individual wing strokes
#define PULSES_PER_CHIRP 7
#define PULSE_INTERVAL 0.036f
#define PULSE_DURATION 0.014f

// Time between chirps
#define CHIRP_INTERVAL_MIN 0.55f
#define CHIRP_INTERVAL_MAX 0.85f

// Calling and resting periods
#define CALL_MIN 2.0f
#define CALL_MAX 6.0f

#define REST_MIN 0.7f
#define REST_MAX 3.5f

// Overall volume
#define cricket_MASTER_VOLUME 0.1f

// Individual cricket volume
#define CRICKET_VOLUME 0.1f

typedef struct {
    uint32_t rng;

    float frequency;
    float phase;

    float volume;
    float pan;

    float chirp_position;
    float chirp_interval;

    float call_remaining;
    float rest_remaining;

    int calling;

} Cricket;

static Cricket cricket_voices[NUM_CRICKETS];

// ==========================================
// RANDOM GENERATOR
// ==========================================

static uint32_t cricket_random_u32(Cricket *c)
{
    c->rng = c->rng * 1664525u + 1013904223u;
    return c->rng;
}

static float cricket_random_float(Cricket *c)
{
    return (float)(cricket_random_u32(c) >> 8) / 16777216.0f;
}

static float cricket_random_range(Cricket *c, float a, float b)
{
    return a + cricket_random_float(c) * (b - a);
}

// ==========================================
// INITIALIZATION
// ==========================================

static void cricket_init_crickets(void)
{
    for (int i = 0; i < NUM_CRICKETS; i++) {

        Cricket *c = &cricket_voices[i];

        c->rng = 1234567u + i * 7919u;

        c->frequency =
            cricket_random_range(c, FREQ_MIN, FREQ_MAX);

        c->phase = cricket_random_range(c, 0.0f, 6.28318f);

        c->volume = cricket_random_range(c, 0.45f, 0.90f);

        c->pan = cricket_random_range(c, -0.85f, 0.85f);

        c->chirp_interval =
            cricket_random_range(c,
                CHIRP_INTERVAL_MIN,
                CHIRP_INTERVAL_MAX);

        c->calling = cricket_random_float(c) > 0.25f;

        c->chirp_position =
            cricket_random_range(c, 0.0f, 0.20f);

        c->call_remaining =
            cricket_random_range(c, CALL_MIN, CALL_MAX);

        c->rest_remaining =
            cricket_random_range(c, REST_MIN, REST_MAX);
    }
}

// ==========================================
// CRICKET CALLING BEHAVIOR
// ==========================================

static float cricket_sample_one(Cricket *c, float dt)
{
    if (c->calling) {

        c->call_remaining -= dt;

        if (c->call_remaining <= 0.0f) {

            c->calling = 0;

            c->rest_remaining =
                cricket_random_range(c, REST_MIN, REST_MAX);
        }

    } else {

        c->rest_remaining -= dt;

        if (c->rest_remaining <= 0.0f) {

            c->calling = 1;

            c->call_remaining =
                cricket_random_range(c, CALL_MIN, CALL_MAX);

            c->chirp_position = 0.0f;

            c->frequency =
                cricket_random_range(c, FREQ_MIN, FREQ_MAX);
        }
    }

    if (!c->calling)
        return 0.0f;

    // ======================================
    // CHIRP CLOCK
    // ======================================

    c->chirp_position += dt;

    if (c->chirp_position >= c->chirp_interval) {
        c->chirp_position -= c->chirp_interval;
    }

    float pulse_number =
        c->chirp_position / PULSE_INTERVAL;

    int pulse = (int)pulse_number;

    if (pulse >= PULSES_PER_CHIRP)
        return 0.0f;

    float pulse_time =
        c->chirp_position -
        pulse * PULSE_INTERVAL;

    if (pulse_time >= PULSE_DURATION)
        return 0.0f;

    // ======================================
    // WING STROKE ENVELOPE
    // ======================================

    float t = pulse_time / PULSE_DURATION;

    float envelope = sinf(cricket_PI * t);

    envelope *= envelope;

    float variation =
        0.85f + 0.15f *
        sinf(pulse * 1.37f + c->phase);

    // ======================================
    // CRICKET TONE
    // ======================================

    float frequency =
        c->frequency *
        (1.0f + 0.0015f * sinf(c->phase * 0.1f));

    c->phase += 2.0f * cricket_PI * frequency * dt;

    if (c->phase >= 2.0f * cricket_PI)
        c->phase -= 2.0f * cricket_PI;

    float fundamental = sinf(c->phase);

    float harmonic2 =
        0.12f * sinf(c->phase * 2.0f);

    float harmonic3 =
        0.035f * sinf(c->phase * 3.0f);

    float sound =
        fundamental + harmonic2 + harmonic3;

    return sound * envelope * variation *
           c->volume * CRICKET_VOLUME;
}

/* ===================== OM CHANT ENGINE ===================== */
/*
 * Reduced-buzz procedural OM chant generator
 * SDL2 / C / Linux / Termux
 *
 * This revision replaces the discontinuous LF-like pulse with a smooth
 * differentiated glottal-flow pulse. It substantially reduces broadband
 * excitation and uses a softer, normalized vocal-tract resonator bank.
 *
 * Build:
 *   gcc om.c -o om $(sdl2-config --cflags --libs) -lm -O2
 */

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* =================== ROCKY OCEAN ENGINE =================== */
#define oc_SAMPLE_RATE 48000
#define oc_CHANNELS 2

#define oc_NUM_SWELL 12
#define oc_NUM_GRAINS 64
#define oc_NUM_FDN 8

#define oc_PI 3.14159265358979323846f

/* ============================================================
   USER ADJUSTABLE PARAMETERS
   ============================================================ */

/* oc_Ocean characteristics */

static float oc_ocean_wind_speed = 7.0f;
static float oc_ocean_wave_height = 1.5f;
static float oc_ocean_depth = 4.0f;

/* Wave timing */

static float oc_wave_interval_min = 5.0f;
static float oc_wave_interval_max = 12.0f;

/* Breaking waves */

static float oc_breaking_intensity = 0.65f;
static float oc_foam_density = 0.75f;
static float oc_turbulence_amount = 0.45f;

/* Rock interactions */

static float oc_rock_splash_density = 0.7f;
static float oc_water_gurgle_amount = 0.65f;

/* Retreating water */

static float oc_receding_intensity = 0.8f;
static float oc_drainage_duration = 4.0f;

/* Spatial audio */

static float oc_ocean_reverb = 0.35f;
static float oc_stereo_width = 0.8f;


/* ============================================================
   CONSTANTS
   ============================================================ */

#define oc_FDN_MAX_DELAY 4096

static const int oc_fdn_lengths[oc_NUM_FDN] = {
    1493, 1601, 1747, 1867,
    1999, 2131, 2281, 2437
};


/* ============================================================
   RANDOM GENERATOR
   ============================================================ */

static uint32_t oc_rng_state = 0xA341316Cu;

static uint32_t oc_random_u32(void)
{
    uint32_t x = oc_rng_state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    oc_rng_state = x;

    return x;
}

static float oc_random_float(void)
{
    return (oc_random_u32() & 0xFFFFFF) / 16777216.0f;
}

static float oc_random_range(float a, float b)
{
    return a + oc_random_float() * (b - a);
}

static float oc_noise(void)
{
    return oc_random_float() * 2.0f - 1.0f;
}


/* ============================================================
   MATH HELPERS
   ============================================================ */

static float oc_clampf(float x, float a, float b)
{
    if (x < a) return a;
    if (x > b) return b;
    return x;
}

static float oc_smoothstep(float x)
{
    x = oc_clampf(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

static float oc_onepole(float input, float *state, float cutoff)
{
    cutoff = oc_clampf(cutoff, 1.0f, oc_SAMPLE_RATE * 0.45f);

    float a = 1.0f - expf(-2.0f * oc_PI * cutoff / oc_SAMPLE_RATE);

    *state += a * (input - *state);

    return *state;
}


/* ============================================================
   JONSWAP-INSPIRED OCEAN SPECTRUM
   ============================================================ */

typedef struct
{
    float frequency;
    float phase;
    float increment;
    float amplitude;

} oc_SwellComponent;


static void oc_init_swell(oc_SwellComponent swell[oc_NUM_SWELL])
{
    const float peak_frequency = 0.11f;
    const float gamma = 3.3f;

    float total = 0.0f;

    for (int i = 0; i < oc_NUM_SWELL; i++)
    {
        float f = 0.055f + i * 0.0135f;

        float sigma = (f <= peak_frequency) ? 0.07f : 0.09f;

        float r =
            expf(
                -0.5f *
                powf(
                    (f - peak_frequency) /
                    (sigma * peak_frequency),
                    2.0f
                )
            );

        /*
         * Simplified JONSWAP spectral density.
         */

        float fp = peak_frequency;

        float spectrum =
            powf(f, -5.0f) *
            expf(-1.25f * powf(fp / f, 4.0f)) *
            powf(gamma, r);

        spectrum = fmaxf(spectrum, 0.0f);

        swell[i].frequency = f;

        swell[i].phase = oc_random_range(0.0f, 2.0f * oc_PI);

        swell[i].increment =
            2.0f * oc_PI * f / oc_SAMPLE_RATE;

        swell[i].amplitude = sqrtf(spectrum);

        total += swell[i].amplitude;
    }

    if (total > 0.0f)
    {
        for (int i = 0; i < oc_NUM_SWELL; i++)
            swell[i].amplitude /= total;
    }
}


/* ============================================================
   GRANULAR WATER SPLASH VOICES
   ============================================================ */

typedef struct
{
    float age;
    float duration;

    float amplitude;

    float filter_state;

    float cutoff;

    float noise_color;

    int active;

} oc_Grain;


static void oc_spawn_grain(
    oc_Grain grains[oc_NUM_GRAINS],
    float intensity,
    int bubble
)
{
    for (int i = 0; i < oc_NUM_GRAINS; i++)
    {
        if (!grains[i].active)
        {
            oc_Grain *g = &grains[i];

            g->active = 1;

            g->age = 0.0f;

            if (bubble)
            {
                g->duration = oc_random_range(0.08f, 0.32f);

                g->cutoff = oc_random_range(250.0f, 900.0f);

                g->amplitude =
                    oc_random_range(0.025f, 0.09f) * intensity;
            }
            else
            {
                g->duration = oc_random_range(0.035f, 0.22f);

                g->cutoff = oc_random_range(900.0f, 4800.0f);

                g->amplitude =
                    oc_random_range(0.025f, 0.13f) * intensity;
            }

            g->filter_state = 0.0f;

            g->noise_color = oc_random_float();

            return;
        }
    }
}


static float oc_process_grains(
    oc_Grain grains[oc_NUM_GRAINS],
    float intensity
)
{
    float output = 0.0f;

    for (int i = 0; i < oc_NUM_GRAINS; i++)
    {
        oc_Grain *g = &grains[i];

        if (!g->active)
            continue;

        g->age += 1.0f / oc_SAMPLE_RATE;

        if (g->age >= g->duration)
        {
            g->active = 0;
            continue;
        }

        float position = g->age / g->duration;

        /*
         * Rounded splash envelope.
         * Avoids sharp clicks and metallic attacks.
         */

        float attack = oc_smoothstep(position * 7.0f);

        float decay = expf(-position * 3.8f);

        float envelope = attack * decay;

        float n = oc_noise();

        float filtered = oc_onepole(
            n,
            &g->filter_state,
            g->cutoff
        );

        /*
         * Each grain has a slightly different noise character.
         */

        float colored =
            filtered * (0.65f + g->noise_color * 0.35f);

        output +=
            colored *
            envelope *
            g->amplitude *
            intensity;
    }

    return output;
}


/* ============================================================
   FEEDBACK DELAY NETWORK REVERB
   ============================================================ */

typedef struct
{
    float buffer[oc_NUM_FDN][oc_FDN_MAX_DELAY];

    int position[oc_NUM_FDN];

    float damping[oc_NUM_FDN];

} oc_FDN;


static void oc_init_fdn(oc_FDN *fdn)
{
    memset(fdn, 0, sizeof(*fdn));
}


static void oc_process_fdn(
    oc_FDN *fdn,
    float input,
    float *left,
    float *right
)
{
    float delayed[oc_NUM_FDN];

    float sum = 0.0f;

    for (int i = 0; i < oc_NUM_FDN; i++)
    {
        delayed[i] =
            fdn->buffer[i][fdn->position[i]];

        sum += delayed[i];
    }

    /*
     * 8-point normalized Hadamard feedback matrix.
     * Fast butterfly form: same transform, only 12 add/subtract pairs
     * instead of repeatedly calculating parity in a nested 8x8 loop.
     */
    float transformed[oc_NUM_FDN];
    memcpy(transformed, delayed, sizeof(transformed));
    for (int span = 1; span < oc_NUM_FDN; span <<= 1)
    {
        for (int base = 0; base < oc_NUM_FDN; base += span << 1)
        {
            for (int k = 0; k < span; ++k)
            {
                float a = transformed[base + k];
                float b = transformed[base + span + k];
                transformed[base + k] = a + b;
                transformed[base + span + k] = a - b;
            }
        }
    }
    for (int i = 0; i < oc_NUM_FDN; ++i)
        transformed[i] *= 0.35355339f;

    float feedback =
        oc_clampf(0.72f + oc_ocean_reverb * 0.17f, 0.0f, 0.93f);

    float output_l = 0.0f;
    float output_r = 0.0f;

    for (int i = 0; i < oc_NUM_FDN; i++)
    {
        float damped = oc_onepole(
            transformed[i],
            &fdn->damping[i],
            4500.0f - oc_ocean_reverb * 2400.0f
        );

        float injection =
            input * 0.12f;

        fdn->buffer[i][fdn->position[i]] =
            injection + damped * feedback;

        fdn->position[i]++;

        if (fdn->position[i] >= oc_fdn_lengths[i])
            fdn->position[i] = 0;

        if (i & 1)
            output_r += delayed[i];
        else
            output_l += delayed[i];
    }

    *left = output_l * 0.16f;
    *right = output_r * 0.16f;

    (void)sum;
}


/* ============================================================
   OCEAN ENGINE
   ============================================================ */

typedef struct
{
    oc_SwellComponent swell[oc_NUM_SWELL];

    oc_Grain grains[oc_NUM_GRAINS];

    oc_FDN reverb;

    /*
     * Filter states.
     */

    float ambient_low;
    float incoming_low;
    float foam_low;
    float foam_high;
    float retreat_low;
    float bubble_low;

    float left_filter;
    float right_filter;

    /*
     * Wave event clock.
     */

    float event_time;

    /*
     * Use double precision for the long-running absolute clock.
     * A float loses sub-second resolution after roughly 174 seconds
     * at 48 kHz, which can prevent the next wave from being scheduled.
     */
    double next_event;

    float event_strength;

    float previous_crash;

    int crash_triggered;

    /*
     * Random micro-splash clock.
     */

    float micro_timer;

    /* Independent small rock-impact timer. */
    float rock_timer;

    /*
     * Slow swell.
     */

    float swell_value;

    double sample_clock;

} oc_Ocean;


static float oc_get_swell(oc_Ocean *ocean)
{
    float value = 0.0f;

    for (int i = 0; i < oc_NUM_SWELL; i++)
    {
        oc_SwellComponent *s = &ocean->swell[i];

        value +=
            sinf(s->phase) *
            s->amplitude;

        s->phase += s->increment;

        if (s->phase >= 2.0f * oc_PI)
            s->phase -= 2.0f * oc_PI;
    }

    return value;
}


static void oc_init_ocean(oc_Ocean *ocean)
{
    memset(ocean, 0, sizeof(*ocean));

    oc_init_swell(ocean->swell);

    oc_init_fdn(&ocean->reverb);

    ocean->next_event =
        oc_random_range(oc_wave_interval_min, oc_wave_interval_max);

    ocean->event_time = -1.0f;

    ocean->micro_timer = 0.1f;
    ocean->rock_timer = oc_random_range(0.12f, 0.45f);
}


/* ============================================================
   WAVE ENVELOPE GENERATION
   ============================================================ */

static void oc_update_wave_event(oc_Ocean *ocean)
{
    float dt = 1.0f / oc_SAMPLE_RATE;

    ocean->sample_clock += dt;

    ocean->event_time +=
        (ocean->event_time >= 0.0f) ? dt : 0.0f;

    if (ocean->event_time < 0.0f &&
        ocean->sample_clock >= ocean->next_event)
    {
        ocean->event_time = 0.0f;

        ocean->crash_triggered = 0;

        /*
         * Randomized wave strength.
         */

        ocean->event_strength =
            oc_random_range(0.75f, 1.15f);

        ocean->next_event =
            ocean->sample_clock +
            oc_random_range(
                oc_wave_interval_min,
                oc_wave_interval_max
            );
    }

    /*
     * A complete wave:
     *
     * 0 - 3 seconds: approach
     * 3 - 5 seconds: breaking
     * 5 - 9 seconds: retreat
     */

    if (ocean->event_time > 10.0f)
    {
        ocean->event_time = -1.0f;
    }
}


/* ============================================================
   SHALLOW-WATER MODEL
   ============================================================ */

static float oc_calculate_shoaling(void)
{
    float offshore_depth =
        fmaxf(oc_ocean_depth, 0.5f);

    /*
     * Approximate depth at the shoreline.
     */

    float shore_depth = 1.2f;

    float shoaling =
        powf(offshore_depth / shore_depth, 0.25f);

    return oc_clampf(shoaling, 0.7f, 1.7f);
}


static float oc_calculate_breaking_energy(
    float swell,
    float shoaling
)
{
    /*
     * Simplified wave-height / depth relationship.
     */

    float height =
        oc_ocean_wave_height *
        shoaling *
        (0.75f + 0.25f * fabsf(swell));

    float breaker_ratio =
        height / 1.2f;

    float energy =
        oc_clampf(
            (breaker_ratio - 0.25f) / 1.5f,
            0.0f,
            1.0f
        );

    return energy;
}


/* ============================================================
   MAIN OCEAN AUDIO SYNTHESIS
   ============================================================ */

static float oc_process_ocean_sample(
    oc_Ocean *ocean,
    float *stereo_left,
    float *stereo_right
)
{
    const float dt = 1.0f / oc_SAMPLE_RATE;

    oc_update_wave_event(ocean);

    /*
     * --------------------------------------------------------
     * 1. oc_Ocean swell
     * --------------------------------------------------------
     */

    float swell = oc_get_swell(ocean);

    ocean->swell_value = swell;

    float swell_energy =
        oc_clampf(0.5f + swell * 0.7f, 0.0f, 1.0f);

    /*
     * --------------------------------------------------------
     * 2. Shallow-water shoaling
     * --------------------------------------------------------
     */

    float shoaling = oc_calculate_shoaling();

    float breaking_energy =
        oc_calculate_breaking_energy(swell, shoaling);

    /*
     * --------------------------------------------------------
     * 3. Wave event envelopes
     * --------------------------------------------------------
     */

    float approach = 0.0f;
    float crash = 0.0f;
    float retreat = 0.0f;

    if (ocean->event_time >= 0.0f)
    {
        float t = ocean->event_time;

        approach = oc_smoothstep(t / 3.0f);

        approach *=
            1.0f - oc_smoothstep((t - 2.8f) / 0.7f);

        /*
         * Smooth, irregular breaking crest.
         */

        float crash_position = (t - 3.2f) / 0.8f;

        crash =
            expf(
                -crash_position *
                crash_position *
                2.0f
            );

        crash = oc_clampf(crash, 0.0f, 1.0f);

        /*
         * Retreating water.
         */

        retreat =
            oc_smoothstep((t - 3.5f) / 1.5f) *
            (1.0f - oc_smoothstep(
                (t - 6.5f) /
                fmaxf(oc_drainage_duration, 1.0f)
            ));
    }

    float strength =
        ocean->event_strength *
        (0.75f + swell_energy * 0.25f);

    /*
     * --------------------------------------------------------
     * 4. Incoming water
     * --------------------------------------------------------
     */

    float incoming_noise = oc_noise();

    float incoming =
        oc_onepole(
            incoming_noise,
            &ocean->incoming_low,
            1500.0f
        );

    incoming *=
        approach *
        strength *
        0.20f;

    /*
     * --------------------------------------------------------
     * 5. Continuous distant ocean ambience
     * --------------------------------------------------------
     */

    float ambient_noise = oc_noise();

    float ambient =
        oc_onepole(
            ambient_noise,
            &ocean->ambient_low,
            550.0f
        );

    float wind_factor =
        oc_clampf(oc_ocean_wind_speed / 10.0f, 0.2f, 1.5f);

    ambient *=
        (0.060f + swell_energy * 0.045f) *
        wind_factor;

    /*
     * --------------------------------------------------------
     * 6. Breaking-wave foam
     * --------------------------------------------------------
     */

    float foam_noise = oc_noise();

    float foam_filtered =
        oc_onepole(
            foam_noise,
            &ocean->foam_low,
            4200.0f
        );

    float foam_body =
        oc_onepole(
            foam_noise,
            &ocean->foam_high,
            700.0f
        );

    float foam =
        (foam_filtered - foam_body) *
        crash *
        oc_foam_density *
        0.28f;

    /*
     * --------------------------------------------------------
     * 7. Turbulent water
     * --------------------------------------------------------
     */

    float turbulence =
        oc_noise() *
        crash *
        oc_turbulence_amount *
        0.12f;

    /*
     * --------------------------------------------------------
     * 8. Breaking wave event
     * --------------------------------------------------------
     */

    float breaker =
        crash *
        oc_breaking_intensity *
        breaking_energy;

    /*
     * --------------------------------------------------------
     * 9. Granular rock splashes
     * --------------------------------------------------------
     */

    if (crash > 0.35f && !ocean->crash_triggered)
    {
        ocean->crash_triggered = 1;

        int count =
            (int)(8.0f + oc_rock_splash_density * 24.0f);

        for (int i = 0; i < count; i++)
        {
            oc_spawn_grain(
                ocean->grains,
                strength * breaking_energy,
                0
            );
        }
    }

    /*
     * Irregular additional splashes around the rocks during a breaker.
     * Each impact is a small cluster, not a single burst of white noise.
     */
    ocean->micro_timer -= dt;
    if (ocean->micro_timer <= 0.0f)
    {
        ocean->micro_timer = oc_random_range(0.025f, 0.115f);
        float probability = crash * oc_rock_splash_density * breaking_energy;
        if (oc_random_float() < probability)
        {
            int droplets = 1 + (int)(oc_random_float() * 3.0f);
            for (int k = 0; k < droplets; ++k)
                oc_spawn_grain(ocean->grains,
                               strength * oc_random_range(0.45f, 0.9f), 0);
            if (oc_random_float() < 0.42f)
                oc_spawn_grain(ocean->grains, strength * 0.65f, 1);
        }
    }

    /*
     * Independent rock-lapping impacts. These continue between the large
     * waves: little surges strike the rock face, scatter droplets, then
     * leave a soft hollow bubble/gurgle underneath.
     */
    ocean->rock_timer -= dt;
    if (ocean->rock_timer <= 0.0f)
    {
        ocean->rock_timer = oc_random_range(0.20f, 0.78f);
        float lap = 0.22f + 0.30f * swell_energy + 0.48f * crash;
        float probability = oc_clampf(lap * oc_rock_splash_density, 0.0f, 0.92f);
        if (oc_random_float() < probability)
        {
            int droplets = 2 + (int)(oc_random_float() * 4.0f);
            float impact = strength * (0.32f + 0.42f * swell_energy);
            for (int k = 0; k < droplets; ++k)
                oc_spawn_grain(ocean->grains,
                               impact * oc_random_range(0.55f, 1.0f), 0);
            /* A couple of low, rounded water gurgles after the splash. */
            if (oc_random_float() < 0.68f)
                oc_spawn_grain(ocean->grains, impact * 0.72f, 1);
        }
    }

    /*
     * --------------------------------------------------------
     * 10. Retreating water
     * --------------------------------------------------------
     */

    float retreat_noise = oc_noise();

    float retreat_filtered =
        oc_onepole(
            retreat_noise,
            &ocean->retreat_low,
            850.0f
        );

    float retreat_sound =
        retreat_filtered *
        retreat *
        oc_receding_intensity *
        0.19f;

    /*
     * --------------------------------------------------------
     * 11. Gurgling and bubbles
     * --------------------------------------------------------
     */

    static float bubble_clock = 0.0f;

    bubble_clock -= dt;

    if (bubble_clock <= 0.0f)
    {
        bubble_clock =
            oc_random_range(0.045f, 0.20f);

        float probability =
            (retreat * 0.7f + crash * 0.3f) *
            oc_water_gurgle_amount;

        if (oc_random_float() < probability)
        {
            oc_spawn_grain(
                ocean->grains,
                strength,
                1
            );
        }
    }

    float bubbles =
        oc_process_grains(
            ocean->grains,
            1.0f
        );

    /*
     * --------------------------------------------------------
     * 12. Combine acoustic layers
     * --------------------------------------------------------
     */

    float dry =
        ambient +
        incoming +
        foam +
        turbulence +
        retreat_sound +
        bubbles * 0.7f;

    /*
     * Additional broad rushing body during the crash.
     */

    dry +=
        oc_noise() *
        breaker *
        0.13f;

    /*
     * --------------------------------------------------------
     * 13. FDN stereo reverb
     * --------------------------------------------------------
     */

    float wet_left = 0.0f;
    float wet_right = 0.0f;

    oc_process_fdn(
        &ocean->reverb,
        dry,
        &wet_left,
        &wet_right
    );

    float left =
        dry + wet_left * oc_ocean_reverb;

    float right =
        dry + wet_right * oc_ocean_reverb;

    /*
     * Subtle stereo decorrelation.
     */

    left += oc_noise() * oc_stereo_width * 0.008f;

    right += oc_noise() * oc_stereo_width * 0.008f;

    /*
     * Final gentle smoothing.
     */

    left = oc_onepole(
        left,
        &ocean->left_filter,
        8500.0f
    );

    right = oc_onepole(
        right,
        &ocean->right_filter,
        8500.0f
    );

    /*
     * Soft saturation prevents digital clipping.
     */

    left = left / (1.0f + fabsf(left));

    right = right / (1.0f + fabsf(right));

    *stereo_left = left;
    *stereo_right = right;

    return dry;
}



/* Rocky ocean replaces the former OM chant stream. Key 0 still controls preset 9. */
static oc_Ocean oc_ocean;
static void ocean_preset_callback(void *userdata, Uint8 *stream, int length)
{
    (void)userdata;
    if (!g_ocean_enabled) { memset(stream, 0, (size_t)length); return; }
    float *out = (float *)stream;
    int frames = length / (int)(sizeof(float) * 2);
    for (int i = 0; i < frames; ++i) {
        float left = 0.0f, right = 0.0f;
        oc_process_ocean_sample(&oc_ocean, &left, &right);
        float gain = preset_volume[9] * 0.58f;
        out[i * 2] = left * gain;
        out[i * 2 + 1] = right * gain;
    }
}

/* =================== END ROCKY OCEAN ENGINE =================== */

// ==========================================
// AUDIO CALLBACK
// ==========================================

static void cricket_audio_callback(
    void *userdata,
    Uint8 *stream,
    int len)
{
    float *out = (float *)stream;
    if (!g_crickets_enabled) {
        memset(stream, 0, (size_t)len);
        return;
    }

    int frames = len / (sizeof(float) * 2);

    const float dt = 1.0f / cricket_SAMPLE_RATE;

    for (int i = 0; i < frames; i++) {

        float left = 0.0f;
        float right = 0.0f;

        for (int j = 0; j < NUM_CRICKETS; j++) {

            Cricket *c = &cricket_voices[j];

            float s = cricket_sample_one(c, dt);

            float lg =
                sqrtf((1.0f - c->pan) * 0.5f);

            float rg =
                sqrtf((1.0f + c->pan) * 0.5f);

            left += s * lg;
            right += s * rg;
        }

        left *= cricket_MASTER_VOLUME;
        right *= cricket_MASTER_VOLUME;

        left = tanhf(left);
        right = tanhf(right);

        out[i * 2] = left * preset_volume[8];
        out[i * 2 + 1] = right * preset_volume[8];
    }
}

// ==========================================
// MAIN
// ==========================================


static void print_volume_bar(int preset)
{
    int filled = (int)(preset_volume[preset] * 10.0f + 0.5f);
    if (filled < 0) filled = 0;
    if (filled > 10) filled = 10;
    for (int i = 0; i < 10; ++i)
        putchar(i < filled ? '#' : '-');
}

static void print_controls(void) {
    printf("\033[2J\033[3J\033[1;1H");
    printf("\nSynthetic\nSoundscape\nGenerator\n\n");

    printf("%c[1] White noise    : %-3s ", selected_preset == 0 ? '>' : ' ',
           g_white_noise_enabled ? "ON" : "OFF");
    print_volume_bar(0); printf("\n");
    printf("%c[2] Fireplace      : %-3s ", selected_preset == 1 ? '>' : ' ',
           g_fire_enabled ? "ON" : "OFF");
    print_volume_bar(1); printf("\n");
    printf("%c[3] Babbling Brook : %-3s ", selected_preset == 2 ? '>' : ' ',
           g_water_enabled ? "ON" : "OFF");
    print_volume_bar(2); printf("\n");
    printf("%c[4] Wind/Air       : %-3s ", selected_preset == 3 ? '>' : ' ',
           g_wind_enabled ? "ON" : "OFF");
    print_volume_bar(3); printf("\n");
    printf("%c[5] Cave Water     : %-3s ", selected_preset == 4 ? '>' : ' ',
           g_cave_enabled ? "ON" : "OFF");
    print_volume_bar(4); printf("\n");
    printf("%c[6] Bamboo Chimes  : %-3s ", selected_preset == 5 ? '>' : ' ',
           g_bamboo_enabled ? "ON" : "OFF");
    print_volume_bar(5); printf("\n");
    printf("%c[7] Birds          : %-3s ", selected_preset == 6 ? '>' : ' ',
           g_birds_enabled ? "ON" : "OFF");
    print_volume_bar(6); printf("\n");
    printf("%c[8] Rain           : %-3s ", selected_preset == 7 ? '>' : ' ',
           g_rain_enabled ? "ON" : "OFF");
    print_volume_bar(7); printf("\n");
    printf("%c[9] Crickets       : %-3s ", selected_preset == 8 ? '>' : ' ',
           g_crickets_enabled ? "ON" : "OFF");
    print_volume_bar(8); printf("\n");
    printf("%c[0] Rocky Ocean    : %-3s ", selected_preset == 9 ? '>' : ' ',
           g_ocean_enabled ? "ON" : "OFF");
    print_volume_bar(9); printf("\n");

    printf("[Q] Quit\n\n");
    printf("Number: select/toggle preset | U: volume up | D: volume down\n");
    printf("Volume: %3d%% (preset %d)\n",
           (int)(preset_volume[selected_preset] * 100.0f + 0.5f),
           selected_preset == 9 ? 0 : selected_preset + 1);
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

    memset(&cave_fluid, 0, sizeof(cave_fluid));
    memset(cave_drop_voices, 0, sizeof(cave_drop_voices));
    memset(cave_bubbles, 0, sizeof(cave_bubbles));
    cave_init_reverb();
    cave_schedule_next();

    SDL_AudioSpec cave_spec = {0};
    cave_spec.freq = cave_SR;
    cave_spec.format = AUDIO_F32SYS;
    cave_spec.channels = 2;
    cave_spec.samples = 1024;
    cave_spec.callback = cave_audio_callback;
    SDL_AudioDeviceID cave_device = SDL_OpenAudioDevice(NULL, 0, &cave_spec, NULL, 0);
    if (!cave_device) fprintf(stderr, "Cave water audio unavailable: %s\n", SDL_GetError());
    else SDL_PauseAudioDevice(cave_device, 0);

    SDL_AudioSpec bamboo_spec = {0};
    bamboo_spec.freq = BCHIME_SAMPLE_RATE;
    bamboo_spec.format = AUDIO_F32SYS;
    bamboo_spec.channels = 2;
    bamboo_spec.samples = 1024;
    bamboo_spec.callback = bchime_audio_callback;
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


    /* Independent cricket stream; original cricket synthesis is preserved. */
    cricket_init_crickets();
    SDL_AudioSpec cricket_spec = {0};
    cricket_spec.freq = cricket_SAMPLE_RATE;
    cricket_spec.format = AUDIO_F32SYS;
    cricket_spec.channels = 2;
    cricket_spec.samples = 512;
    cricket_spec.callback = cricket_audio_callback;
    SDL_AudioDeviceID cricket_device =
        SDL_OpenAudioDevice(NULL, 0, &cricket_spec, NULL, 0);
    if (!cricket_device)
        fprintf(stderr, "Cricket audio unavailable: %s\\n", SDL_GetError());
    else
        SDL_PauseAudioDevice(cricket_device, 0);

    /* Independent rocky-ocean stream; key 0 toggles it. */
    oc_rng_state ^= (uint32_t)time(NULL) ^ 0x9e3779b9u;
    if (!oc_rng_state) oc_rng_state = 1;
    oc_init_ocean(&oc_ocean);
    SDL_AudioSpec ocean_spec = {0};
    ocean_spec.freq = oc_SAMPLE_RATE;
    ocean_spec.format = AUDIO_F32SYS;
    ocean_spec.channels = 2;
    ocean_spec.samples = 1024;
    ocean_spec.callback = ocean_preset_callback;
    SDL_AudioDeviceID ocean_device = SDL_OpenAudioDevice(NULL, 0, &ocean_spec, NULL, 0);
    if (!ocean_device)
        fprintf(stderr, "Ocean audio unavailable: %s\n", SDL_GetError());
    else
        SDL_PauseAudioDevice(ocean_device, 0);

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
                if (key == '1') { selected_preset = 0; g_white_noise_enabled = !g_white_noise_enabled; }
                else if (key == '2') { selected_preset = 1; g_fire_enabled = !g_fire_enabled; }
                else if (key == '3') { selected_preset = 2; g_water_enabled = !g_water_enabled; }
                else if (key == '4') { selected_preset = 3; g_wind_enabled = !g_wind_enabled; }
                else if (key == '5') { selected_preset = 4; g_cave_enabled = !g_cave_enabled; }
                else if (key == '6') { selected_preset = 5; g_bamboo_enabled = !g_bamboo_enabled; }
                else if (key == '7') { selected_preset = 6; g_birds_enabled = !g_birds_enabled; }
                else if (key == '8') { selected_preset = 7; g_rain_enabled = !g_rain_enabled; }
                else if (key == '9') { selected_preset = 8; g_crickets_enabled = !g_crickets_enabled; }
                else if (key == '0') { selected_preset = 9; g_ocean_enabled = !g_ocean_enabled; }
                else if (key == 'u' || key == 'U') {
                    preset_volume[selected_preset] += PRESET_VOLUME_STEP;
                    if (preset_volume[selected_preset] > 1.0f)
                        preset_volume[selected_preset] = 1.0f;
                }
                else if (key == 'd' || key == 'D') {
                    preset_volume[selected_preset] -= PRESET_VOLUME_STEP;
                    if (preset_volume[selected_preset] < 0.0f)
                        preset_volume[selected_preset] = 0.0f;
                }
                else if (key == 'q' || key == 'Q') g_running = 0;
                print_controls();
            }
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
    if (cave_device) { SDL_PauseAudioDevice(cave_device, 1); SDL_CloseAudioDevice(cave_device); }
    if (bamboo_device) { SDL_PauseAudioDevice(bamboo_device, 1); SDL_CloseAudioDevice(bamboo_device); }
    if (birds_device) { SDL_PauseAudioDevice(birds_device, 1); SDL_CloseAudioDevice(birds_device); }
    if (rain_device) { SDL_PauseAudioDevice(rain_device, 1); SDL_CloseAudioDevice(rain_device); }
    if (cricket_device) { SDL_PauseAudioDevice(cricket_device, 1); SDL_CloseAudioDevice(cricket_device); }
    if (ocean_device) { SDL_PauseAudioDevice(ocean_device, 1); SDL_CloseAudioDevice(ocean_device); }
    if (royal_device) {
        SDL_PauseAudioDevice(royal_device, 1);
        SDL_CloseAudioDevice(royal_device);
    }
    printf("\nCleaning up...\n");
    SDL_Quit();
    return 0;
}
