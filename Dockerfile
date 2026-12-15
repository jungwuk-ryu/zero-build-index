# Linux x86-64 environment for building, verifying and benchmarking ZBI on any
# machine with Docker (Windows, macOS, Linux).
#   docker build -t zbi .
#   docker run --rm -v "$PWD/data:/zbi/data" zbi                                    # quickstart, 20M keys
#   docker run --rm -v "$PWD/data:/zbi/data" zbi bash scripts/quickstart.sh --full  # official SOSD files
#   docker run --rm -it -v "$PWD/data:/zbi/data" zbi bash                           # a shell
# The data folder is mounted so the generated files survive the container.
# Apple Silicon: add --platform linux/amd64 to build and run (emulated, slower).
# Timings inside Docker are not the project's measurement conditions (REPORT 5.1).
FROM ubuntu:24.04
RUN apt-get update \
 && apt-get install -y --no-install-recommends g++ cmake make python3 python3-numpy \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /zbi
COPY . .
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release > /dev/null && cmake --build build -j
CMD ["bash", "scripts/quickstart.sh"]
