FROM debian:trixie-slim

RUN apt-get update \
    && apt-get install --yes --no-install-recommends \
        cppcheck curl gcc libc6-dev make netcat-openbsd python3 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --create-home builder

WORKDIR /home/builder/c-network-toolkit
RUN chown builder:builder .
USER builder
COPY --chown=builder:builder Makefile ./
COPY --chown=builder:builder src src
COPY --chown=builder:builder tests tests
COPY --chown=builder:builder examples examples
RUN make

CMD ["make", "check"]
