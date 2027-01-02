# leviathan plus the race runner. Build context: the repo. There is no inkcell in
# here, so the Makefile leaves out the terminal interface, which a race never opens.
FROM gcc:13
RUN apt-get update && apt-get install -y --no-install-recommends libjsoncpp-dev libmd4c-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src/leviathan
COPY Makefile main.cpp server_main.cpp ./
COPY vendor vendor
COPY src src
# A compile job takes up to 1 GB, so one per core can run a desktop out of memory.
ARG JOBS=4
RUN make -j"$JOBS" leviathan && rm -rf build
COPY manifests manifests
COPY evals/local-race evals/local-race
ENTRYPOINT ["python3", "evals/local-race/race.py"]
