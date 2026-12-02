# ClusterFuzzLite builder. Clang, libc++, and libFuzzer come from base-builder.
# Digest-pinned so Scorecard Pinned-Dependencies accepts the image; Dependabot
# updates the digest with the docker ecosystem.
FROM gcr.io/oss-fuzz-base/base-builder@sha256:97c95b82b75d46f22d35fcc8f9d1d70e8bd410ba0f234b2575560e5f00749433

# No extra packages in the image. build.sh compiles parser and tokenizer and
# installs zlib headers when they are missing.
COPY . $SRC/nesso
WORKDIR $SRC/nesso
COPY .clusterfuzzlite/build.sh $SRC/build.sh
