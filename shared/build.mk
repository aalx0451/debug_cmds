include $(dir $(lastword $(MAKEFILE_LIST)))project.mk

OBJS      = $(addsuffix .o,$(basename $(SRCS)))
OPTFLAGS ?= -O3
LTOFLAGS ?= -flto=full -fvisibility=hidden
DEFS      = -DPROJECT='"$(PROJECT)"' -DPROJECT_VERSION='"$(PROJECT_VERSION)"'
CFLAGS   ?= -isysroot $(SDK)/ -target armv7-apple-ios6 -std=gnu23 $(OPTFLAGS) $(LTOFLAGS) $(INCFLAGS)
ARC      ?= -fobjc-arc
OBJCFLAGS ?= $(CFLAGS) $(ARC)
LDFLAGS  ?= $(LIBS)
LDID     ?= ldid

ifeq ($(VERBOSE),1)
V =
v = @\#
else
V = @
v = @
endif

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$vprintf '  LD\t%s\n' '$@'
	$V$(CC) $(CFLAGS) $(OBJS) $(LDFLAGS) -o $@
	$vprintf '  LDID\t%s\n' '$@'
	$V$(LDID) -S$(ENT) $@

%.o: %.c
	$vprintf '  CC\t%s\n' '$<'
	$V$(CC) $(CFLAGS) $(DEFS) -c $< -o $@

%.o: %.m
	$vprintf '  OBJC\t%s\n' '$<'
	$V$(CC) $(OBJCFLAGS) $(DEFS) -c $< -o $@

clean:
	$vprintf '  CLEAN\n'
	$Vrm -rf $(TARGET) $(OBJS)
