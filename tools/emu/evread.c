// Throwaway: log key events and count ABS events on an evdev node for N seconds.
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
int main(int argc, char **argv) {
  int fd = open(argv[1], O_RDONLY | O_NONBLOCK); if (fd < 0) { perror("open"); return 1; }
  int secs = argc > 2 ? atoi(argv[2]) : 5; time_t end = time(NULL) + secs; long abs_ev[64] = {0};
  while (time(NULL) < end) {
    struct pollfd p = {fd, POLLIN}; if (poll(&p, 1, 100) <= 0) continue;
    struct input_event e; while (read(fd, &e, sizeof e) == sizeof e) {
      if (e.type == EV_KEY) printf("key %d %s\n", e.code, e.value ? "down" : "up");
      else if (e.type == EV_ABS && e.code < 64) abs_ev[e.code]++;
    }
  }
  for (int i = 0; i < 64; i++) if (abs_ev[i]) printf("abs %d: %ld events\n", i, abs_ev[i]);
  return 0;
}
