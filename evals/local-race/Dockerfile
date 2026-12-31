# leviathan plus the race runner. Build context: the repo; inkcell comes in as a
# named context (infra/docker-compose.yml).
FROM gcc:13
RUN apt-get update && apt-get install -y --no-install-recommends libjsoncpp-dev libmd4c-dev \
    && rm -rf /var/lib/apt/lists/*
# src/server needs a newer cpp-httplib than vendor/ holds.
ADD --checksum=sha256:1f99e51881c4c9d0649b27c611442c2f4d9bcfec5a22a14d5fcd1f8106f730b4 \
    https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.56.0/httplib.h /usr/local/include/httplib.h
RUN chmod 644 /usr/local/include/httplib.h
WORKDIR /src/leviathan
COPY --from=inkcell include /src/inkcell/include
COPY --from=inkcell modules /src/inkcell/modules
COPY --from=inkcell src /src/inkcell/src
COPY --from=inkcell Makefile /src/inkcell/Makefile
COPY Makefile main.cpp server_main.cpp ./
COPY vendor vendor
COPY src src
RUN make -j"$(nproc)" leviathan && rm -rf build ../inkcell/build
COPY manifests manifests
COPY evals/local-race evals/local-race
ENTRYPOINT ["python3", "evals/local-race/race.py"]
