IMAGE ?= ydb-sdk-benchmarks:local
RUST_IMAGE ?= ydb-sdk-benchmarks:rust
CPP_IMAGE ?= ydb-sdk-benchmarks:cpp
TOOLS_IMAGE ?= ydb-sdk-benchmarks:tools
SCENARIO ?= scenarios/topic-smoke.json
REPEAT ?= 5
LOCAL_YDB ?= 0

.PHONY: help image rust-image cpp-image tools-image compare report test rust-run cpp-run ydb-down

help:
	@echo 'make compare [SCENARIO=path] [REPEAT=5] [LOCAL_YDB=1]'
	@echo 'make report RUN_DIR=results/scenario/latest'
	@echo 'make rust-run [SCENARIO=path] [LOCAL_YDB=1]'
	@echo 'make cpp-run [SCENARIO=path] [LOCAL_YDB=1]'
	@echo 'make test'
	@echo 'make ydb-down'

image:
	docker build --target runner --tag "$(IMAGE)" .

rust-image:
	docker build --target rust --tag "$(RUST_IMAGE)" .

cpp-image:
	docker build --target cpp --tag "$(CPP_IMAGE)" .

tools-image:
	docker build --target tools --tag "$(TOOLS_IMAGE)" .

compare: image
	BENCHMARK_IMAGE="$(IMAGE)" BENCHMARK_LOCAL_YDB="$(LOCAL_YDB)" ./scripts/docker-run compare "$(SCENARIO)" "$(REPEAT)"

report: tools-image
	@test -n "$(RUN_DIR)" || { echo 'RUN_DIR is required' >&2; exit 2; }
	BENCHMARK_IMAGE="$(TOOLS_IMAGE)" ./scripts/docker-run report "$(RUN_DIR)"

test: tools-image
	BENCHMARK_IMAGE="$(TOOLS_IMAGE)" ./scripts/docker-run test

rust-run: rust-image
	BENCHMARK_IMAGE="$(RUST_IMAGE)" BENCHMARK_LOCAL_YDB="$(LOCAL_YDB)" ./scripts/docker-run rust-run "$(SCENARIO)"

cpp-run: cpp-image
	BENCHMARK_IMAGE="$(CPP_IMAGE)" BENCHMARK_LOCAL_YDB="$(LOCAL_YDB)" ./scripts/docker-run cpp-run "$(SCENARIO)"

ydb-down:
	docker compose --project-directory . down
