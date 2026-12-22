# Builds the waveform parser: build/wave
#
#   make              VCD and FST
#   make FSDB=1       also FSDB, through Verdi's FsdbReader (not redistributable)
#
# FSDB needs FSDB_READER_HOME=<verdi>/share/FsdbReader, or VERDI_HOME.

CXX ?= g++
CC ?= gcc
OPT ?= -O2

FSDB ?= 0
OBJ := build/obj$(if $(filter 1,$(FSDB)),-fsdb)

CXXFLAGS += -std=c++17 $(OPT) -Wall -Wextra
CFLAGS += -std=gnu11 $(OPT) -w
LDLIBS := -lz

SRCS := main protocol search util hierarchy signal vcd fst
ifeq ($(FSDB),1)
  FSDB_READER_HOME ?= $(VERDI_HOME)/share/FsdbReader
  ifeq ($(wildcard $(FSDB_READER_HOME)/ffrAPI.h),)
    $(error FSDB=1 needs FSDB_READER_HOME=<verdi>/share/FsdbReader (or VERDI_HOME); no ffrAPI.h under '$(FSDB_READER_HOME)')
  endif
  FSDB_LIB := $(FSDB_READER_HOME)/linux64
  SRCS += fsdb
  CXXFLAGS += -DWAVE_FSDB -I$(FSDB_READER_HOME)
  # The reader only ships as shared objects; bake their location in so the
  # binary runs without LD_LIBRARY_PATH.
  LDFLAGS += -L$(FSDB_LIB) -Wl,-rpath,$(FSDB_LIB)
  LDLIBS += -lnffr -lnsys -lpthread -ldl
endif

OBJS := $(SRCS:%=$(OBJ)/%.o) $(OBJ)/fstapi.o $(OBJ)/fastlz.o $(OBJ)/lz4.o
HDRS := $(wildcard src/*.hpp src/*.def)

VARIANT := build/.variant-$(FSDB)

build/wave: $(OBJS) $(VARIANT)
	@mkdir -p build
	$(CXX) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

$(VARIANT):
	@mkdir -p build
	@rm -f build/.variant-*
	@touch $@

$(OBJ)/%.o: src/%.cpp $(HDRS)
	@mkdir -p $(OBJ)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

$(OBJ)/%.o: third_party/libfst/src/%.c
	@mkdir -p $(OBJ)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf build

.PHONY: clean
