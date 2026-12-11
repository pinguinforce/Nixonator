CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -pedantic -O2
PREFIX ?= /usr/local

PKG_CONFIG ?= pkg-config
GTKMM_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtkmm-3.0)
GTKMM_LIBS := $(shell $(PKG_CONFIG) --libs gtkmm-3.0)

TARGET := nixonator
SRCS := src/main.cpp src/utils.cpp src/nixos.cpp
OBJS := $(SRCS:.cpp=.o)

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CXX) $(CXXFLAGS) $(GTKMM_CFLAGS) -I./src -o $@ $(SRCS) $(GTKMM_LIBS)

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET)

clean:
	rm -f $(TARGET) $(OBJS)

run: $(TARGET)
	./$(TARGET)

.PHONY: all install clean run
