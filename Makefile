# Thin wrapper around CMake and the scripts (Linux; `make help` lists the targets).
# The real build is CMakeLists.txt; on Windows use CMake directly or scripts\quickstart.ps1.
BUILD ?= build
SOSD_DATA ?= $(CURDIR)/data
export SOSD_DATA

.PHONY: help build quick exhaustive full data data-sosd data-adv verify-paths verify-full clean
help:
	@echo "make build        CMake Release build into $(BUILD)/ (v5 tools, plus $(BUILD)/v2/zbi_r8bench)"
	@echo "make quick        scripts/quickstart.sh: 20M-key data, random checks, demo, mini benchmark (~2 min)"
	@echo "make exhaustive   the same plus every uint32 value per file and call mode (~5 min)"
	@echo "make full         quickstart on the official 200M-key SOSD files (1.6 GB of disk)"
	@echo "make data         official SOSD files + skewed/certificate test files into \$$SOSD_DATA (default data/)"
	@echo "make verify-paths every answering path forced (anchors, model, packed, table, AVX2, SSE2), 2^32 each; VERIFY_FILE=... (default 20M sparse)"
	@echo "make verify-full  the full suite of REPORT 4 / 7.7 (2^32 x many files, ~20 min on 4 cores); logs in work/verify"
	@echo "make clean        remove $(BUILD)/ and work/ (keeps data/)"

build:
	cmake -S . -B $(BUILD) -DCMAKE_BUILD_TYPE=Release
	cmake --build $(BUILD) -j

quick:
	bash scripts/quickstart.sh
exhaustive:
	bash scripts/quickstart.sh --exhaustive
full:
	bash scripts/quickstart.sh --full

data: data-sosd data-adv
data-sosd:
	mkdir -p $(SOSD_DATA)
	test -f $(SOSD_DATA)/uniform_sparse_200M_uint32 || python3 tools/gen_sosd_uniform.py $(SOSD_DATA)
data-adv:
	mkdir -p $(SOSD_DATA)/adv $(SOSD_DATA)/adv_cert
	python3 tools/gen_adversarial.py $(SOSD_DATA)/adv
	python3 tools/gen_cert_adversarial.py $(SOSD_DATA)/adv_cert

# Every answering path forced on one file (CI runs this on the 20M-key sparse file).
VERIFY_FILE ?= $(SOSD_DATA)/uniform_sparse_20M_uint32
verify-paths: build
	test -f $(VERIFY_FILE) || python3 tools/gen_sosd_uniform.py $(SOSD_DATA) 20000000
	B=$(CURDIR)/$(BUILD) bash bench/verify_paths.sh $(VERIFY_FILE)

# Logs go to work/verify so that the committed logs in results/ stay as measured.
verify-full: build data
	mkdir -p work/verify
	R=$(CURDIR)/work/verify B=$(CURDIR)/$(BUILD) bash bench/verify_final.sh
	R=$(CURDIR)/work/verify B=$(CURDIR)/$(BUILD) bash bench/verify_model.sh
	R=$(CURDIR)/work/verify B=$(CURDIR)/$(BUILD) bash bench/verify_simd.sh
	@! grep -h '^exit=' work/verify/*.txt | grep -v '^exit=0' && echo "VERIFY_FULL_OK: every run exited 0"

clean:
	rm -rf $(BUILD) work
