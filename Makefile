CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
TARGET   := cup_rush
SRC      := cup_rush.cpp

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
    LIBS := -lncurses
else
    LIBS := -lncursesw
endif

all: $(TARGET)

$(TARGET): $(SRC)
	$(CXX) $(CXXFLAGS) -o $@ $< $(LIBS)

run: $(TARGET)
	./$(TARGET) maps/xartis.txt

local: $(TARGET)
	./$(TARGET) maps/xartis.txt --local --bot

host: $(TARGET)
	./$(TARGET) maps/xartis.txt --host

clean:
	rm -f $(TARGET)

.PHONY: all run local host clean
