# ClusterFuzzLite builder. Clang, libc++, and libFuzzer come from base-builder.
# Digest-pinned so Scorecard Pinned-Dependencies accepts the image; Dependabot
# updates the digest with the docker ecosystem.
FROM gcr.io/oss-fuzz-base/base-builder@sha256:6f68d13622ef46991d1d5b2a04164dd5c3fa0cd87d520b434b3d367e2b30d1db

# No extra packages in the image. build.sh compiles parser and tokenizer and
# installs zlib headers when they are missing.
COPY . $SRC/nesso
WORKDIR $SRC/nesso
COPY .clusterfuzzlite/build.sh $SRC/build.sh
