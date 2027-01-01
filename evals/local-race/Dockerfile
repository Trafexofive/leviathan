# leviathan plus the race runner. Build context: the repo; inkcell comes in as a
# named context (infra/docker-compose.yml).
FROM gcc:13
RUN apt-get update && apt-get install -y --no-install-recommends libjsoncpp-dev libmd4c-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src/leviathan
COPY --from=inkcell include /src/inkcell/include
COPY --from=inkcell src /src/inkcell/src
COPY --from=inkcell Makefile /src/inkcell/Makefile
COPY --from=inkcell examples/folders.mk /src/inkcell/examples/folders.mk
COPY Makefile main.cpp server_main.cpp ./
COPY vendor vendor
COPY src src
# A compile job takes up to 1 GB, so one per core can run a desktop out of memory.
ARG JOBS=4
RUN make -j"$JOBS" leviathan && rm -rf build ../inkcell/build
COPY manifests manifests
COPY evals/local-race evals/local-race
ENTRYPOINT ["python3", "evals/local-race/race.py"]
