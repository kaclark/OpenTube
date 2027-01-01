CC ?= cc
EMCC ?= emcc
CFLAGS ?= -O2
ADDRESS ?= 127.0.0.1:8881
FIO_REV = 983fbecaf4ec3397c945e0125068478be4415ed4
CJSON_REV = c859b25da02955fef659d658b8f324b5cde87be3

# A runtime-only Linux installation of libcurl may lack development headers.
ifneq ($(shell pkg-config --exists libcurl 2>/dev/null && echo yes),yes)
CURL_HEADER = .deps/curl/curl.h
CURL_LIBS = -l:libcurl.so.4
else
CURL_LIBS = $(shell pkg-config --libs libcurl)
CURL_CFLAGS = $(shell pkg-config --cflags libcurl)
endif

.PHONY: all run clean
all: opentube public/index.html

run: all
	./opentube $(ADDRESS)

opentube: src/server.c src/instance.h src/subscriptions.h src/imports.h src/previews.h Makefile .deps/fio-stl.h .deps/cJSON.c .deps/cJSON.h $(CURL_HEADER)
	$(CC) $(CFLAGS) -DNDEBUG $(CURL_CFLAGS) -I.deps $< .deps/cJSON.c -o $@ -pthread -lm $(CURL_LIBS)

# Publish the loader and its exact Wasm module together. Switch HTML last so
# cached pages can keep using a previous build while the new one is deployed.
SHELL_FILES = src/index.html public/app.js public/app.wasm public/style.css public/sw.js \
              public/manifest.json $(wildcard public/*.svg public/*.png public/*.woff2 public/*.webp)
public/index.html: $(SHELL_FILES) Makefile
	@set -eu; \
	build=$$(sha256sum $(SHELL_FILES) | sha256sum | cut -c1-16); \
	grep -q 'app[.]wasm' public/app.js; \
	cp public/app.wasm public/ot-$$build.wasm; \
	sed "s/app[.]wasm/ot-$$build.wasm/g" public/app.js > public/ot-$$build.js; \
	cp public/style.css public/ot-$$build.css; \
	sed "s/@BUILD@/$$build/g" src/index.html > $@.tmp; \
	mv $@.tmp $@

public/app.js public/app.wasm &: Makefile src/app.c src/browser.h src/import_ui.h src/instance.h src/invidious.h .deps/cJSON.c .deps/cJSON.h
	$(EMCC) -std=c11 -Wall -Wextra -Oz -I.deps src/app.c .deps/cJSON.c \
		-sENVIRONMENT=web -sALLOW_MEMORY_GROWTH -sFILESYSTEM=0 -sEXPORTED_FUNCTIONS=_main,_free,_malloc \
		-sEXPORTED_RUNTIME_METHODS=ccall,lengthBytesUTF8,stringToUTF8 -o public/app.js

.deps:
	mkdir -p $@

.deps/curl/curl.h: | .deps
	curl -fsSL https://curl.se/download/curl-8.5.0.tar.xz -o .deps/curl.tar.xz
	echo "42ab8db9e20d8290a3b633e7fbb3cec15db34df65fd1015ef8ac1e4723750eeb  .deps/curl.tar.xz" | sha256sum -c -
	tar -xJf .deps/curl.tar.xz --strip-components=2 -C .deps curl-8.5.0/include/curl

.deps/fio-stl.h: | .deps
	curl -fsSL https://raw.githubusercontent.com/facil-io/cstl/$(FIO_REV)/fio-stl.h -o $@.tmp
	echo "7597141fdbef6f80839d521670931d2dd38659d16f5752f09f748525e4725c46  $@.tmp" | sha256sum -c -
	mv $@.tmp $@

.deps/cJSON.c .deps/cJSON.h &: | .deps
	curl -fsSL https://raw.githubusercontent.com/DaveGamble/cJSON/$(CJSON_REV)/cJSON.c -o .deps/cJSON.c.tmp
	curl -fsSL https://raw.githubusercontent.com/DaveGamble/cJSON/$(CJSON_REV)/cJSON.h -o .deps/cJSON.h.tmp
	echo "298581a04a36c0165da4b0aade235c23088cb2faa58651d720ea2f3706ed0b0d  .deps/cJSON.c.tmp" | sha256sum -c -
	echo "25b0145150d500498e4d209cec69c18c42cf818bffcc54690be3b895a2a16dee  .deps/cJSON.h.tmp" | sha256sum -c -
	mv .deps/cJSON.c.tmp .deps/cJSON.c
	mv .deps/cJSON.h.tmp .deps/cJSON.h

clean:
	rm -f opentube public/app.js public/app.wasm public/index.html public/index.html.tmp
	rm -f public/ot-*.js public/ot-*.wasm public/ot-*.css
