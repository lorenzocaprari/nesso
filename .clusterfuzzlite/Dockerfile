# ClusterFuzzLite builder. Clang, libc++, and libFuzzer come from base-builder.
# Digest-pinned so Scorecard Pinned-Dependencies accepts the image; Dependabot
# updates the digest with the docker ecosystem.
FROM gcr.io/oss-fuzz-base/base-builder@sha256:2746059e813327461cb39b5002d7297e9ee6a7294c8de4413102db192a5b8d5f

# No extra packages in the image. build.sh compiles parser and tokenizer and
# installs zlib headers when they are missing.
COPY . $SRC/nesso
WORKDIR $SRC/nesso
COPY .clusterfuzzlite/build.sh $SRC/build.sh
