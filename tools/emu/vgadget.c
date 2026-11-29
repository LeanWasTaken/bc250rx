// Throwaway probe: emulate USB controllers on dummy_hcd via raw_gadget.
//   vgadget gip [seconds]          real Xbox Series wired descriptors (captured
//                                  from 045e:0b12 fw 0x050f), GIP input packets
//   vgadget gipvendor [seconds]    same plus an extra vendor interface 3 (bulk)
//   vgadget gipvendor --minimal [seconds]
//                                  receiver layout: interface 0 GIP (ff/47/d0, EP 02/82)
//                                  and interface 1 vendor side channel (ff/00/00, bulk
//                                  05/85); no audio interfaces
//   vgadget dualsense [seconds]    DualSense 054c:0ce6 USB HID with feature reports
// Logs every control request and OUT packet with a monotonic timestamp.
#include <errno.h>
#include <fcntl.h>
#include <linux/hid.h>
#include <linux/usb/ch9.h>
#include <linux/usb/raw_gadget.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static int fd;
static double t0;
static volatile int stop_flag;
static int minimal;
static enum { M_GIP, M_GIPVENDOR, M_DUALSENSE } mode;

static double now(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}
static void logx(const char *tag, const uint8_t *d, unsigned n) {
  printf("[%7.3f] %s (%u):", now() - t0, tag, n);
  for (unsigned i = 0; i < n && i < 64; i++) printf(" %02x", d[i]);
  printf("\n"); fflush(stdout);
}

// ---------- descriptors ----------
static uint8_t dev_desc[18];
static uint8_t cfg_desc[512];
static unsigned cfg_len;
static const char *strings[4];

static unsigned hex2bin(const char *h, uint8_t *out) {
  unsigned n = 0;
  for (; h[0] && h[1]; h += 2) { unsigned v; sscanf(h, "%2x", &v); out[n++] = (uint8_t)v; }
  return n;
}

// Captured from /sys/bus/usb/devices/4-1/descriptors of a real Series controller.
static const char *gip_real =
    "12010002ff47d0405e04120b0f050102030109027700030100a0fa0904000002ff47d00007050203400004070582034000040904000102ff47d00007050203400004070582034000020904010000ff47d0000904010102ff47d00007050301e40001070583014000010904020000ff47d0000904020102ff47d0000705040240000007058402400000";

// DualSense USB HID: vendor-page reports with the sizes hid-playstation expects.
static const uint8_t ds_rdesc[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01,
    0x85, 0x01, 0x06, 0x00, 0xFF, 0x09, 0x20, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x3F, 0x81, 0x02, // in 1: 63
    0x85, 0x02, 0x09, 0x21, 0x95, 0x3E, 0x91, 0x02,                                                             // out 2: 62
    0x85, 0x05, 0x09, 0x22, 0x95, 0x28, 0xB1, 0x02,                                                             // feat 5: 40
    0x85, 0x09, 0x09, 0x23, 0x95, 0x13, 0xB1, 0x02,                                                             // feat 9: 19
    0x85, 0x20, 0x09, 0x24, 0x95, 0x3F, 0xB1, 0x02,                                                             // feat 0x20: 63
    0xC0,
};

static void build_descriptors(void) {
  if (mode == M_GIP || mode == M_GIPVENDOR) {
    uint8_t all[512];
    unsigned n = hex2bin(gip_real, all);
    memcpy(dev_desc, all, 18);
    cfg_len = n - 18;
    memcpy(cfg_desc, all + 18, cfg_len);
    if (minimal) {
      static const uint8_t c[] = {0x09, 0x02, 0, 0, 0x02, 0x01, 0x00, 0xa0, 0xfa,
                                  0x09, 0x04, 0x00, 0x00, 0x02, 0xff, 0x47, 0xd0, 0x00,
                                  0x07, 0x05, 0x02, 0x03, 0x40, 0x00, 0x04,
                                  0x07, 0x05, 0x82, 0x03, 0x40, 0x00, 0x04,
                                  0x09, 0x04, 0x01, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00,
                                  0x07, 0x05, 0x05, 0x02, 0x40, 0x00, 0x00,
                                  0x07, 0x05, 0x85, 0x02, 0x40, 0x00, 0x00};
      memcpy(cfg_desc, c, sizeof(c));
      cfg_len = sizeof(c);
    } else if (mode == M_GIPVENDOR) {
      // interface 3: vendor class 0xff/0x00/0x00, bulk 0x05 OUT + 0x85 IN, 64 bytes
      const uint8_t extra[] = {0x09, 0x04, 0x03, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00,
                               0x07, 0x05, 0x05, 0x02, 0x40, 0x00, 0x00,
                               0x07, 0x05, 0x85, 0x02, 0x40, 0x00, 0x00};
      memcpy(cfg_desc + cfg_len, extra, sizeof(extra));
      cfg_len += sizeof(extra);
      cfg_desc[4] += 1; // bNumInterfaces
    }
    cfg_desc[2] = cfg_len & 0xff; cfg_desc[3] = cfg_len >> 8;
    strings[1] = "Microsoft"; strings[2] = "Controller"; strings[3] = "097110962230534";
  } else {
    const uint8_t d[18] = {0x12, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x40, 0x4c, 0x05, 0xe6, 0x0c,
                           0x00, 0x01, 0x01, 0x02, 0x00, 0x01};
    memcpy(dev_desc, d, 18);
    const uint8_t c[] = {0x09, 0x02, 0, 0, 0x01, 0x01, 0x00, 0xc0, 0xfa,
                         0x09, 0x04, 0x00, 0x00, 0x02, 0x03, 0x00, 0x00, 0x00,
                         0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, sizeof(ds_rdesc), 0x00,
                         0x07, 0x05, 0x84, 0x03, 0x40, 0x00, 0x04,
                         0x07, 0x05, 0x03, 0x03, 0x40, 0x00, 0x04};
    memcpy(cfg_desc, c, sizeof(c)); cfg_len = sizeof(c);
    cfg_desc[2] = cfg_len;
    strings[1] = "Sony Interactive Entertainment"; strings[2] = "DualSense Wireless Controller";
  }
}

// ---------- raw gadget helpers ----------
struct ep0_io { struct usb_raw_ep_io io; uint8_t data[1024]; };
static int ep0_write(const void *d, unsigned n) {
  struct ep0_io b = {.io = {.ep = 0, .flags = 0, .length = n}};
  memcpy(b.data, d, n);
  return ioctl(fd, USB_RAW_IOCTL_EP0_WRITE, &b);
}
static int ep0_read(uint8_t *out, unsigned n) {
  struct ep0_io b = {.io = {.ep = 0, .flags = 0, .length = n}};
  int r = ioctl(fd, USB_RAW_IOCTL_EP0_READ, &b);
  if (r > 0 && out) memcpy(out, b.data, r);
  return r;
}
static void ep0_stall(void) { ioctl(fd, USB_RAW_IOCTL_EP0_STALL, 0); }

static int ep_in = -1, ep_out = -1, ep_vin = -1, ep_vout = -1;
static int configured;

static int enable_ep(uint8_t addr) {
  // Find the endpoint descriptor in cfg_desc (first match) and enable it.
  for (unsigned i = 0; i + 7 <= cfg_len; i += cfg_desc[i]) {
    if (cfg_desc[i + 1] == USB_DT_ENDPOINT && cfg_desc[i + 2] == addr) {
      struct usb_endpoint_descriptor e;
      memcpy(&e, cfg_desc + i, USB_DT_ENDPOINT_SIZE);
      int h = ioctl(fd, USB_RAW_IOCTL_EP_ENABLE, &e);
      if (h < 0) { printf("EP_ENABLE 0x%02x failed: %s\n", addr, strerror(errno)); }
      else printf("enabled ep 0x%02x -> handle %d\n", addr, h);
      return h;
    }
    if (!cfg_desc[i]) break;
  }
  return -1;
}

static void on_set_configuration(void) {
  if (configured) { ep0_read(NULL, 0); return; }
  if (mode == M_DUALSENSE) { ep_in = enable_ep(0x84); ep_out = enable_ep(0x03); }
  else {
    ep_out = enable_ep(0x02); ep_in = enable_ep(0x82);
    if (mode == M_GIPVENDOR) { ep_vout = enable_ep(0x05); ep_vin = enable_ep(0x85); }
  }
  ioctl(fd, USB_RAW_IOCTL_VBUS_DRAW, 0xfa);
  ioctl(fd, USB_RAW_IOCTL_CONFIGURE, 0);
  configured = 1;
  ep0_read(NULL, 0);
}

// ---------- DualSense feature reports ----------
static unsigned ds_feature(uint8_t id, uint8_t *out) {
  memset(out, 0, 64);
  out[0] = id;
  if (id == 0x05) { // calibration, 41 bytes
    int16_t v[17] = {0, 0, 0, 8800, -8800, 8800, -8800, 8800, -8800, 540, 540, 8192, -8192, 8192, -8192, 8192, -8192};
    memcpy(out + 1, v, sizeof(v));
    return 41;
  }
  if (id == 0x09) { // pairing info, 20 bytes: MAC at 1..6
    const uint8_t mac[6] = {0x01, 0xee, 0xdd, 0xcc, 0xbb, 0xaa};
    memcpy(out + 1, mac, 6);
    return 20;
  }
  if (id == 0x20) { // firmware info, 64 bytes
    uint32_t hw = 0x00000613, fw = 0x0110002a; uint16_t upd = 0x0224;
    memcpy(out + 24, &hw, 4); memcpy(out + 28, &fw, 4); memcpy(out + 44, &upd, 2);
    return 64;
  }
  return 0;
}

// ---------- control dispatch ----------
static void handle_control(const struct usb_ctrlrequest *c) {
  uint16_t wValue = c->wValue, wIndex = c->wIndex, wLength = c->wLength;
  uint8_t type = c->bRequestType & USB_TYPE_MASK;
  char tag[96];
  snprintf(tag, sizeof(tag), "SETUP %02x %02x v=%04x i=%04x l=%u", c->bRequestType, c->bRequest, wValue, wIndex, wLength);
  if (!(type == USB_TYPE_STANDARD && c->bRequest == USB_REQ_GET_DESCRIPTOR)) logx(tag, NULL, 0);
  if (type == USB_TYPE_STANDARD) {
    switch (c->bRequest) {
    case USB_REQ_GET_DESCRIPTOR: {
      uint8_t dt = wValue >> 8, idx = wValue & 0xff;
      if (dt == USB_DT_DEVICE) { ep0_write(dev_desc, wLength < 18 ? wLength : 18); return; }
      if (dt == USB_DT_CONFIG) { ep0_write(cfg_desc, wLength < cfg_len ? wLength : cfg_len); return; }
      if (dt == USB_DT_STRING) {
        uint8_t s[256];
        if (idx == 0) { s[0] = 4; s[1] = 3; s[2] = 0x09; s[3] = 0x04; ep0_write(s, wLength < 4 ? wLength : 4); return; }
        if (idx < 4 && strings[idx]) {
          unsigned n = strlen(strings[idx]);
          s[0] = 2 + 2 * n; s[1] = 3;
          for (unsigned k = 0; k < n; k++) { s[2 + 2 * k] = strings[idx][k]; s[3 + 2 * k] = 0; }
          ep0_write(s, wLength < s[0] ? wLength : s[0]); return;
        }
        ep0_stall(); return;
      }
      if (dt == HID_DT_REPORT && mode == M_DUALSENSE) {
        ep0_write(ds_rdesc, wLength < sizeof(ds_rdesc) ? wLength : sizeof(ds_rdesc)); return;
      }
      logx("  -> unknown descriptor, stall", NULL, 0);
      ep0_stall(); return;
    }
    case USB_REQ_SET_CONFIGURATION: on_set_configuration(); return;
    case USB_REQ_SET_INTERFACE: ep0_read(NULL, 0); return;
    case USB_REQ_GET_STATUS: { uint8_t z[2] = {0, 0}; ep0_write(z, 2); return; }
    case USB_REQ_GET_INTERFACE: { uint8_t z = 0; ep0_write(&z, 1); return; }
    case USB_REQ_CLEAR_FEATURE: case USB_REQ_SET_FEATURE: ep0_read(NULL, 0); return;
    }
  } else if (type == USB_TYPE_CLASS && mode == M_DUALSENSE) {
    if (c->bRequest == HID_REQ_GET_REPORT) {
      uint8_t out[64]; unsigned n = ds_feature(wValue & 0xff, out);
      if (n) { ep0_write(out, wLength < n ? wLength : n); logx("  -> feature reply", out, n < 8 ? n : 8); return; }
      logx("  -> unknown feature, stall", NULL, 0); ep0_stall(); return;
    }
    if (c->bRequest == HID_REQ_SET_IDLE) { ep0_read(NULL, 0); return; }
    if (c->bRequest == HID_REQ_SET_REPORT) {
      uint8_t b[256]; int r = ep0_read(b, wLength); if (r > 0) logx("  SET_REPORT data", b, r); return;
    }
  }
  if (c->bRequestType & USB_DIR_IN) { logx("  -> unhandled IN, stall", NULL, 0); ep0_stall(); }
  else if (wLength) { uint8_t b[256]; int r = ep0_read(b, wLength); logx("  unhandled OUT data", b, r > 0 ? r : 0); }
  else ep0_read(NULL, 0);
}

// ---------- endpoint threads ----------
struct ep_io { struct usb_raw_ep_io io; uint8_t data[256]; };
static int ep_write(int h, const uint8_t *d, unsigned n) {
  struct ep_io b = {.io = {.ep = h, .flags = 0, .length = n}};
  memcpy(b.data, d, n);
  return ioctl(fd, USB_RAW_IOCTL_EP_WRITE, &b);
}

static void *out_thread(void *arg) {
  int which = (int)(intptr_t)arg;
  while (!stop_flag) {
    int h = which ? ep_vout : ep_out;
    if (h < 0) { usleep(10000); continue; }
    struct ep_io b = {.io = {.ep = h, .flags = 0, .length = 256}};
    int r = ioctl(fd, USB_RAW_IOCTL_EP_READ, &b);
    if (r < 0) { if (errno != EINTR && errno != ESHUTDOWN) usleep(10000); continue; }
    logx(which ? "VENDOR OUT" : "OUT", b.data, r);
  }
  return NULL;
}

static void *in_thread(void *arg) {
  (void)arg;
  uint8_t seq = 0; double last_keepalive = 0, next = 0;
  while (!stop_flag) {
    if (ep_in < 0) { usleep(10000); continue; }
    double t = now() - t0;
    if (t < next) { usleep(1000); continue; }
    next = t + 0.008;
    int sec = (int)t; double frac = t - sec;
    if (mode == M_DUALSENSE) {
      uint8_t r[64] = {0x01, 0x80, 0x80, 0x80, 0x80, 0, 0, seq++, 0x08};
      if (t > 5) {
        if (sec % 2 == 0) r[8] |= 0x20;           // Cross
        else r[10] |= 0x01;                       // PS button (odd s)
        r[5] = (uint8_t)(frac * 255);             // L2 ramp
      }
      r[33] = 0x80; r[37] = 0x80;                 // no touch contacts
      if (ep_write(ep_in, r, 64) < 0 && errno == ESHUTDOWN) usleep(10000);
    } else {
      if (t - last_keepalive > 1.0) { // real controller keepalive: 03 20 seq 04 8b 01 00 00
        uint8_t k[8] = {0x03, 0x20, seq++, 0x04, 0x8b, 0x01, 0x00, 0x00};
        ep_write(ep_in, k, 8); last_keepalive = t;
      }
      uint8_t p[48] = {0x20, 0x00, seq++, 0x2c};  // GIP input, 44-byte payload (fw 5.5+)
      if (t > 5) {
        if (sec % 2 == 0) p[4] |= 0x10;           // A
        else p[22] |= 0x01;                       // Share: payload byte 18 = packet[len-26]
        uint16_t lt = (uint16_t)(frac * 1023); p[6] = lt & 0xff; p[7] = lt >> 8;
      }
      if (ep_write(ep_in, p, 48) < 0 && errno == ESHUTDOWN) usleep(10000);
    }
  }
  return NULL;
}

static void on_signal(int s) { (void)s; stop_flag = 1; }

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s gip|gipvendor|dualsense [--minimal] [seconds]\n", argv[0]); return 2; }
  int seconds = 20;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--minimal")) minimal = 1;
    else seconds = atoi(argv[i]);
  }
  mode = !strcmp(argv[1], "gip") ? M_GIP : !strcmp(argv[1], "gipvendor") ? M_GIPVENDOR : M_DUALSENSE;
  signal(SIGINT, on_signal); signal(SIGTERM, on_signal);
  build_descriptors();
  t0 = now();
  fd = open("/dev/raw-gadget", O_RDWR);
  if (fd < 0) { perror("open /dev/raw-gadget"); return 1; }
  struct usb_raw_init init = {0};
  strcpy((char *)init.driver_name, "dummy_udc");
  strcpy((char *)init.device_name, "dummy_udc.0");
  init.speed = USB_SPEED_FULL;
  if (ioctl(fd, USB_RAW_IOCTL_INIT, &init) < 0) { perror("INIT"); return 1; }
  if (ioctl(fd, USB_RAW_IOCTL_RUN, 0) < 0) { perror("RUN"); return 1; }
  pthread_t ti, to, tv;
  pthread_create(&ti, NULL, in_thread, NULL);
  pthread_create(&to, NULL, out_thread, (void *)0);
  pthread_create(&tv, NULL, out_thread, (void *)1);
  alarm(seconds);
  signal(SIGALRM, on_signal);
  while (!stop_flag) {
    struct { struct usb_raw_event ev; uint8_t data[sizeof(struct usb_ctrlrequest)]; } e;
    e.ev.type = 0; e.ev.length = sizeof(e.data);
    if (ioctl(fd, USB_RAW_IOCTL_EVENT_FETCH, &e) < 0) { if (errno == EINTR) continue; perror("EVENT_FETCH"); break; }
    switch (e.ev.type) {
    case USB_RAW_EVENT_CONNECT: logx("CONNECT", NULL, 0); break;
    case USB_RAW_EVENT_CONTROL: handle_control((struct usb_ctrlrequest *)e.ev.data); break;
    case USB_RAW_EVENT_RESET: logx("RESET", NULL, 0); break;
    case USB_RAW_EVENT_DISCONNECT: logx("DISCONNECT", NULL, 0); break;
    case USB_RAW_EVENT_SUSPEND: logx("SUSPEND", NULL, 0); break;
    case USB_RAW_EVENT_RESUME: logx("RESUME", NULL, 0); break;
    default: printf("event %u\n", e.ev.type);
    }
  }
  printf("exiting\n");
  _exit(0); // closing fd tears the gadget down; blocked threads die with the process
}
