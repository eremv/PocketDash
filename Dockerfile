FROM --platform=linux/amd64 debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    git make ca-certificates libc6-i386 lib32z1 lib32stdc++6 python3 \
    && rm -rf /var/lib/apt/lists/*
ARG SDK_REF=5.19
RUN git clone --depth 1 --filter=blob:none --sparse --branch "$SDK_REF" https://github.com/pocketbook/SDK_6.3.0.git /opt/pb-sdk \
    && cd /opt/pb-sdk && git sparse-checkout set SDK-A13
ENV SDK_ROOT=/opt/pb-sdk/SDK-A13
ENV PATH="/opt/pb-sdk/SDK-A13/usr/bin:${PATH}"
WORKDIR /work
ENTRYPOINT ["sh", "tools/build-in-container.sh"]
