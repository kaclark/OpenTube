FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates curl emscripten gcc libc6-dev libcurl4-openssl-dev make pkg-config \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /build
COPY Makefile ./
RUN make .deps/fio-stl.h .deps/cJSON.c .deps/cJSON.h
COPY src/ src/
COPY public/style.css public/sw.js public/manifest.json public/*.svg public/*.woff2 public/*.png public/*.webp public/
RUN make -j2 && rm public/app.js public/app.wasm
COPY public/ public/

FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /srv/opentube
COPY --from=build /build/opentube ./
COPY --from=build /build/public/ public/
USER 1000:1000
EXPOSE 8881
HEALTHCHECK --interval=30s --timeout=4s --start-period=10s --retries=3 \
    CMD ["curl", "-fsS", "-o", "/dev/null", "http://127.0.0.1:8881/config"]
ENTRYPOINT ["./opentube"]
CMD ["0.0.0.0:8881"]
