// Replay a sensor trace recorded with the firmware's /trace command through
// the event detector, and print the events it produces next to the ones the
// device reported (E lines), so threshold changes can be checked on real data.
//
//   tools/host/events_test/build/replay trace.csv
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "pet/events.h"

int main(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s trace.csv\n", argv[0]); return 1; }
  FILE* f = fopen(argv[1], "r");
  if (!f) { perror(argv[1]); return 1; }
  pet::EventDetector d;
  char line[256];
  unsigned long t0 = 0;
  bool have_t0 = false;
  int n_dev = 0, n_host = 0;
  while (fgets(line, sizeof line, f)) {
    char k = line[0];
    if (line[1] != ',') continue;              // boot logs etc. share the port
    unsigned long t = strtoul(line + 2, nullptr, 10);
    if (!have_t0) { t0 = t; have_t0 = true; }
    const char* p = strchr(line + 2, ',');
    float v[6] = {0};
    if (p) sscanf(p + 1, "%f,%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
    switch (k) {
      case 'I': d.imu(t, v[0], v[1], v[2], v[3], v[4], v[5]); break;
      case 'M': d.micLevel(t, v[0]); break;
      case 'B': d.battery(t, (int)v[0], v[1] != 0); break;
      case 'K': d.keyPressed(t); break;
      case 'T': d.typedMessage(t); break;
      case 'E': {
        char name[32] = {0};
        if (p) sscanf(p + 1, "%31[^,\n]", name);
        printf("%8.2fs  device  %s\n", (t - t0) / 1000.0, name);
        n_dev++;
        break;
      }
      default: break;
    }
    pet::Event e;
    while (d.poll(&e)) {
      printf("%8.2fs  host    %s", (e.t_ms - t0) / 1000.0, pet::evName(e.type));
      if (e.arg) printf(" %u", e.arg);
      printf("\n");
      n_host++;
    }
  }
  fclose(f);
  printf("events: device %d, host %d\n", n_dev, n_host);
  return 0;
}
