PROG = config.cgi
SRCS = config.c cameras.c disks.c recorder.c secrets.c

PKGS = fcgi axstorage glib-2.0 gio-2.0
CFLAGS += $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_PATH) pkg-config --cflags $(PKGS))
LDLIBS += $(shell PKG_CONFIG_PATH=$(PKG_CONFIG_PATH) pkg-config --libs $(PKGS)) -lpthread
LDFLAGS += -Wl,-z,noexecstack

CFLAGS += -Wall -Wextra -Werror=implicit-function-declaration

all: $(PROG)

$(PROG): $(SRCS)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

clean:
	rm -f $(PROG) *.o