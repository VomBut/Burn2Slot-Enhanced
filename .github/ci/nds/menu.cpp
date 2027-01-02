// SPDX-License-Identifier: GPL-3.0-or-later
// Headless libretro frontend for B2S. Only read-only ROM analysis. No Slot-2 cartridge.
#include "libretro.h"
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <unistd.h>
#include <vector>
using namespace std;
map<string, string> vars;
static char root[4096];
static int frame;
void logfn(retro_log_level level, const char *msg, ...) {
  if (level < 1)
    return;
  va_list a;
  va_start(a, msg);
  vfprintf(stderr, msg, a);
  va_end(a);
}
bool env(unsigned n, void *d) {
  switch (n) {
  case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
  case RETRO_ENVIRONMENT_GET_CORE_ASSETS_DIRECTORY:
  case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
    *(const char **)d = root;
    return true;
  case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
    return *static_cast<retro_pixel_format *>(d) == RETRO_PIXEL_FORMAT_XRGB8888;
  case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
    ((retro_log_callback *)d)->log = logfn;
    return true;
  case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
    *(unsigned *)d = 2;
    return true;
  case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
  case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL: {
    auto opt = n == RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2
                   ? (retro_core_options_v2 *)d
                   : ((retro_core_options_v2_intl *)d)->us;
    for (auto p = opt->definitions; p->key; p++) {
      vars[p->key] = p->default_value ? p->default_value : p->values[0].value;
      string key = p->key;
      if (key == "melonds_jit_enable")
        vars[key] = "disabled";
      if (key == "melonds_render_mode")
        vars[key] = "software";
      if (key == "melonds_homebrew_sdcard" || key == "melonds_homebrew_sync_sdcard_to_host")
        vars[key] = "enabled";
      if (key == "melonds_screen_layout1")
        vars[key] = "top-bottom";
    }
    return true;
  }
  case RETRO_ENVIRONMENT_GET_VARIABLE: {
    auto v = (retro_variable *)d;
    auto it = vars.find(v->key);
    v->value = it == vars.end() ? nullptr : it->second.c_str();
    return v->value != nullptr;
  }
  case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
    *(bool *)d = false;
    return true;
  case RETRO_ENVIRONMENT_SET_GEOMETRY:
  case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
  case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
  case RETRO_ENVIRONMENT_SET_VARIABLES:
  case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
  case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    return true;
  case RETRO_ENVIRONMENT_SHUTDOWN:
    fprintf(stderr, "shutdown\n");
    exit(4);
  default:
    return false;
  }
}
void video(const void *data, unsigned w, unsigned h, size_t pitch) {
  if (!data || frame % 60 || w != 256 || h != 384 || pitch < 4 * w)
    return;
  char path[64];
  snprintf(path, sizeof path, "frame-%04d.ppm", frame);
  FILE *f = fopen(path, "wb");
  if (!f)
    exit(5);
  fprintf(f, "P6\n%u %u\n255\n", w, h);
  for (unsigned y = 0; y < h; y++)
    for (unsigned x = 0; x < w; x++) {
      auto a = (const unsigned char *)data + y * pitch + x * 4;
      fputc(a[2], f);
      fputc(a[1], f);
      fputc(a[0], f);
    }
  if (ferror(f) || fclose(f))
    exit(6);
}
int16_t input(unsigned port, unsigned dev, unsigned /*index*/, unsigned id) {
  if (port || dev != RETRO_DEVICE_JOYPAD)
    return 0;
  if (frame >= 80 && frame < 86)
    return id == RETRO_DEVICE_ID_JOYPAD_DOWN;
  if (frame >= 140 && frame < 146)
    return id == RETRO_DEVICE_ID_JOYPAD_Y;
  if (frame >= 200 && frame < 206)
    return id == RETRO_DEVICE_ID_JOYPAD_SELECT;
  if (frame >= 260 && frame < 266)
    return id == RETRO_DEVICE_ID_JOYPAD_Y;
  if (frame >= 320 && frame < 326)
    return id == RETRO_DEVICE_ID_JOYPAD_SELECT;
  if (frame >= 380 && frame < 386)
    return id == RETRO_DEVICE_ID_JOYPAD_UP;
  if (frame == 440 || frame == 500 || frame == 620 || frame == 740)
    return id == RETRO_DEVICE_ID_JOYPAD_A;
  if (frame == 680)
    return id == RETRO_DEVICE_ID_JOYPAD_DOWN;
  if (frame == 560 || frame == 800)
    return id == RETRO_DEVICE_ID_JOYPAD_B;
  return 0;
}
int main(int argc, char **argv) {
  if (argc != 2 || !getcwd(root, sizeof root))
    return 2;
  retro_set_environment(env);
  retro_set_video_refresh(video);
  retro_set_input_poll([] {});
  retro_set_input_state(input);
  retro_set_audio_sample([](int16_t, int16_t) {});
  retro_set_audio_sample_batch([](const int16_t *, size_t n) { return n; });
  retro_init();
  ifstream in(argv[1], ios::binary);
  vector<char> data((istreambuf_iterator<char>(in)), {});
  retro_game_info info{argv[1], data.data(), data.size(), nullptr};
  if (!retro_load_game(&info))
    return 3;
  for (frame = 1; frame <= 840; frame++)
    retro_run();
  retro_unload_game();
  retro_deinit();
}
