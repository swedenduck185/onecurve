/* Creates a virtual mouse, sends N reports of (dx, dy), and prints the total
 * movement that comes out of its evdev node (i.e. after onecurve.ko). */
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>

static void emit(int fd, int type, int code, int val)
{
	struct input_event ev = { 0 };
	ev.type = type; ev.code = code; ev.value = val;
	if (write(fd, &ev, sizeof ev) != sizeof ev) { perror("write"); exit(1); }
}

int main(int argc, char **argv)
{
	int dx = atoi(argv[1]), dy = atoi(argv[2]), n = atoi(argv[3]);
	int u = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
	if (u < 0) { perror("uinput"); return 1; }
	ioctl(u, UI_SET_EVBIT, EV_KEY); ioctl(u, UI_SET_KEYBIT, BTN_LEFT); ioctl(u, UI_SET_KEYBIT, BTN_RIGHT);
	ioctl(u, UI_SET_EVBIT, EV_REL); ioctl(u, UI_SET_RELBIT, REL_X); ioctl(u, UI_SET_RELBIT, REL_Y);
	struct uinput_setup us = { 0 };
	us.id.bustype = BUS_USB; us.id.vendor = 0x1234; us.id.product = 0x5678;
	strcpy(us.name, "onecurve test mouse");
	ioctl(u, UI_DEV_SETUP, &us);
	ioctl(u, UI_DEV_CREATE);
	char sys[64] = "", path[256];
	ioctl(u, UI_GET_SYSNAME(sizeof sys), sys);
	usleep(500000);
	snprintf(path, sizeof path, "/sys/devices/virtual/input/%s", sys);
	DIR *d = opendir(path);
	struct dirent *e;
	char node[300] = "";
	while (d && (e = readdir(d)))
		if (!strncmp(e->d_name, "event", 5)) snprintf(node, sizeof node, "/dev/input/%s", e->d_name);
	if (d) closedir(d);
	int r = open(node, O_RDONLY | O_NONBLOCK);
	if (r < 0) { perror(node); return 1; }
	usleep(200000);
	long long sx = 0, sy = 0;
	int frames = 0, dropped = 0;
	struct pollfd p = { r, POLLIN, 0 };
	/* read as we go: evdev's client buffer is small and drops on overflow */
	for (int i = 0; i <= n; i++) {
		if (i < n) {
			if (dx) emit(u, EV_REL, REL_X, dx);
			if (dy) emit(u, EV_REL, REL_Y, dy);
			emit(u, EV_SYN, SYN_REPORT, 0);
		}
		while (poll(&p, 1, i < n ? 50 : 500) > 0) {
			struct input_event ev;
			int got = 0;
			while (read(r, &ev, sizeof ev) == sizeof ev) {
				got = 1;
				if (ev.type == EV_REL && ev.code == REL_X) sx += ev.value;
				if (ev.type == EV_REL && ev.code == REL_Y) sy += ev.value;
				if (ev.type == EV_SYN && ev.code == SYN_REPORT) frames++;
				if (ev.type == EV_SYN && ev.code == SYN_DROPPED) dropped++;
			}
			if (!got || i < n) break;
		}
	}
	if (dropped) { fprintf(stderr, "evdev dropped events (%d)\n", dropped); return 2; }
	printf("%lld %lld %d\n", sx, sy, frames);
	ioctl(u, UI_DEV_DESTROY);
	return 0;
}
