# Builds every testbench of the model comparison into build/.
# Run inside the dev container (repo mounted at /workspace):
#     make -C compare          build everything
#     make -C compare run      build, then run all experiments
#     make -C compare clean
# The models' sources must be downloaded first: compare/models/fetch.sh (on the host).

SYSTEMC_HOME = /opt/systemc
LIB          = /workspace/library
SIZES        = 16 64 128 256 1024

ROOT := $(abspath ..)
B    := build

# ---------------------------------------------------------------- SystemC flags
SC_INC   := -I$(SYSTEMC_HOME)/include -I$(SYSTEMC_HOME)/src
SC_LIBS  := -L$(SYSTEMC_HOME)/lib-linux64 -Wl,-rpath,$(SYSTEMC_HOME)/lib-linux64 -lsystemc -lm -lpthread
ML_INC   := -I$(LIB)/matchlib_connections-master/include -I$(LIB)/matchlib-main/cmod/include \
            -I$(LIB)/Boost-Preprocessor-master/include -I$(LIB)/rapidjson-master/include \
            -I$(LIB)/ac_types-master/include -I$(LIB)/ac_simutils-master/include \
            -I$(LIB)/matchlib_examples/include
ML_DEF   := -DSC_ALLOW_DEPRECATED_IEEE_API -DSC_INCLUDE_DYNAMIC_PROCESSES -DBOOST_NULLPTR=nullptr
SC_FLAGS := -std=c++17 -O2 $(SC_INC) $(ML_INC) $(ML_DEF) -I$(ROOT) -Itb

# ---------------------------------------------------------------- Verilator flags
VL_FLAGS := -Wno-fatal -Wno-lint -Wno-style -O3 --x-assign fast --x-initial fast
VL_CFLAGS = -O2 -std=c++17 -I$(CURDIR)/tb

# ---------------------------------------------------------------- targets
FFT_TIMED   := $(foreach n,$(SIZES),$(B)/fft_timed_n$(n))
R2DIF       := $(foreach n,$(SIZES),$(B)/r2dif_n$(n))
CORES       := $(foreach n,$(SIZES),$(B)/abstract_core_n$(n) $(B)/r2dif_core_n$(n))
ACCELLERA   := $(B)/accellera_flpt $(B)/accellera_fxpt
DBLCLOCKFFT := $(foreach n,$(SIZES),$(B)/dblclockfft_n$(n)/tb)
R22SDF      := $(B)/r22sdf_n64/tb $(B)/r22sdf_n128/tb $(B)/r22sdf_n1024/tb
FFT_ACCEL   := $(foreach n,$(SIZES),$(B)/fft_accel_n$(n)/tb)

.PHONY: all run clean
all: $(FFT_TIMED) $(R2DIF) $(CORES) $(ACCELLERA) $(DBLCLOCKFFT) $(R22SDF) $(FFT_ACCEL)

run: all
	python3 scripts/run_compare.py

clean:
	rm -rf $(B)

$(B):
	mkdir -p $(B)

# ---- the abstract model and the R2DIF model (SystemC) ------------------------
# FFT engines on their own
$(B)/fft_timed_n%: tb/tb_fft_engine.cpp tb/stimulus_io.h $(ROOT)/src/fft_timed.h | $(B)
	g++ $(SC_FLAGS) -I$(ROOT)/src -DFFT_N=$* $< $(SC_LIBS) -o $@

$(B)/r2dif_n%: tb/tb_fft_engine.cpp tb/stimulus_io.h | $(B)
	g++ $(SC_FLAGS) -Imodels/r2dif/src -DR2DIF_ENGINE -DFFT_N=$* $< $(SC_LIBS) -o $@

# Whole Cores (DMA + FFT + AXI memory), same testbench for both
$(B)/abstract_core_n%: tb/tb_core_compare.cpp tb/stimulus_io.h $(wildcard $(ROOT)/src/*.h) | $(B)
	g++ $(SC_FLAGS) -I$(ROOT)/src -DCORE_N=$* $< $(SC_LIBS) -o $@

$(B)/r2dif_core_n%: tb/tb_core_compare.cpp tb/stimulus_io.h | $(B)
	g++ $(SC_FLAGS) -Imodels/r2dif/src -DR2DIF_CORE -DCORE_N=$* $< $(SC_LIBS) -o $@

# ---- Accellera SystemC FFT example (N=16), from the installed SystemC ----------
# fft_flpt waits "while (data_valid == true)", so it reads each input before it
# is valid (fixed later on SystemC main). Patch that one line.
$(B)/accellera_fxpt: tb/tb_accellera_fft.cpp tb/stimulus_io.h | $(B)
	rm -rf $@_src && mkdir -p $@_src
	cp $(SYSTEMC_HOME)/examples/sysc/fft/fft_fxpt/fft.h $(SYSTEMC_HOME)/examples/sysc/fft/fft_fxpt/fft.cpp $@_src/
	g++ $(SC_FLAGS) -I$@_src -DACCELLERA_FXPT $< $@_src/fft.cpp $(SC_LIBS) -o $@

$(B)/accellera_flpt: tb/tb_accellera_fft.cpp tb/stimulus_io.h | $(B)
	rm -rf $@_src && mkdir -p $@_src
	cp $(SYSTEMC_HOME)/examples/sysc/fft/fft_flpt/fft.h $(SYSTEMC_HOME)/examples/sysc/fft/fft_flpt/fft.cpp $@_src/
	sed -i 's/while (data_valid == true);/while (data_valid != true);/' $@_src/fft.cpp
	grep -q 'while (data_valid != true);' $@_src/fft.cpp
	g++ $(SC_FLAGS) -I$@_src $< $@_src/fft.cpp $(SC_LIBS) -o $@

# ---- dblclockfft: generate the Verilog for size N, then Verilate --------------
$(B)/dblclockfft_n%/tb: tb/tb_dblclockfft.cpp tb/stimulus_io.h
	rm -rf $(@D) && mkdir -p $(@D)
	$(MAKE) -s -C models/dblclockfft/sw fftgen
	models/dblclockfft/sw/fftgen -f $* -1 -k 1 -n 16 -p 0 -d $(CURDIR)/$(@D) -a $(CURDIR)/$(@D)/fftsize.h > /dev/null
	cd $(@D) && verilator --cc fftmain.v $(VL_FLAGS) --exe $(CURDIR)/$< -CFLAGS "$(VL_CFLAGS) -I$(CURDIR)/$(@D)" > /dev/null
	$(MAKE) -s -j4 -C $(@D)/obj_dir -f Vfftmain.mk > /dev/null
	cp $(@D)/obj_dir/Vfftmain $@

# ---- r22sdf: the repo ships one top level per size (64, 128, 1024) ----------------------------
R22_FILES_64   := FFT64.v Twiddle64.v SdfUnit.v Butterfly.v DelayBuffer.v Multiply.v
R22_FILES_128  := FFT128.v Twiddle128.v SdfUnit.v SdfUnit2.v Butterfly.v DelayBuffer.v Multiply.v
R22_FILES_1024 := FFT1024_32B.v Twiddle1024_32B.v SdfUnit_TC.v TwiddleConvert8.v Butterfly.v DelayBuffer.v Multiply.v
R22_WIDTH_64   := 16
R22_WIDTH_128  := 16
R22_WIDTH_1024 := 32

$(B)/r22sdf_n%/tb: tb/tb_r22sdf.cpp tb/stimulus_io.h
	rm -rf $(@D) && mkdir -p $(@D)
	cd $(@D) && verilator --cc $(addprefix $(CURDIR)/models/r22sdf/verilog/,$(R22_FILES_$*)) \
	    --top-module FFT --prefix VFFT --unroll-count 4096 --unroll-stmts 1000000 $(VL_FLAGS) \
	    --exe $(CURDIR)/$< -CFLAGS "$(VL_CFLAGS) -DR22_N=$* -DR22_WIDTH=$(R22_WIDTH_$*)" > /dev/null
	$(MAKE) -s -j4 -C $(@D)/obj_dir -f VFFT.mk > /dev/null
	cp $(@D)/obj_dir/VFFT $@

# ---- fft-accelerator-fpga: generate the twiddle ROM for size N, then Verilate --
ACCEL_SRC := $(CURDIR)/models/fft-accelerator-fpga

$(B)/fft_accel_n%/tb: tb/tb_fft_accel.cpp tb/stimulus_io.h
	rm -rf $(@D) && mkdir -p $(@D)
	python3 $(ACCEL_SRC)/tools/gen_twiddle.py --n $* --width 16 -o $(@D)/twiddle_rom.v > /dev/null
	cd $(@D) && verilator --cc $(ACCEL_SRC)/fft/src/fft_core.v $(ACCEL_SRC)/fft/src/sample_ram.v twiddle_rom.v \
	    --top-module fft_core -GN=$* -GW=16 -GTW=16 $(VL_FLAGS) \
	    --exe $(CURDIR)/$< -CFLAGS "$(VL_CFLAGS) -DACCEL_N=$* -DACCEL_W=16" > /dev/null
	$(MAKE) -s -j4 -C $(@D)/obj_dir -f Vfft_core.mk > /dev/null
	cp $(@D)/obj_dir/Vfft_core $@
