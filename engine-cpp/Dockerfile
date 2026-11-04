# halmosd judge worker.
# The build stage compiles with -Werror and runs the unit tests, so an image
# can only be produced from a tree whose tests pass.

FROM ubuntu:24.04 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends g++ cmake make pkg-config libpq-dev libhiredis-dev \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt ./
COPY src ./src
COPY tests ./tests
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DHALMOS_WERROR=ON \
 && cmake --build build -j"$(nproc)" \
 && ctest --test-dir build --output-on-failure \
 && strip build/halmosd

FROM ubuntu:24.04
RUN apt-get update \
 && apt-get install -y --no-install-recommends libpq5 libhiredis1.1.0 \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --uid 10001 --no-create-home --shell /usr/sbin/nologin halmos
COPY --from=build /src/build/halmosd /usr/local/bin/halmosd
USER 10001
ENTRYPOINT ["/usr/local/bin/halmosd"]
