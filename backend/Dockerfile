# halmos.gg API. The build stage vets and unit-tests the code, so an image is
# only produced from a passing tree. The runtime image is Alpine for busybox
# `wget`, which the compose healthcheck uses.

FROM golang:1.23-alpine AS build
WORKDIR /src
COPY go.mod go.sum ./
RUN go mod download
COPY cmd ./cmd
COPY internal ./internal
RUN go vet ./... \
 && go test ./... \
 && CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o /out/api ./cmd/api

FROM alpine:3.20
# /data/uploads is owned by the app user so a fresh named volume mounted
# there inherits that ownership (the root filesystem stays read-only).
RUN adduser -D -H -u 10002 halmos \
 && mkdir -p /data/uploads \
 && chown 10002:10002 /data/uploads
COPY --from=build /out/api /app/api
USER 10002
EXPOSE 8080
ENTRYPOINT ["/app/api"]
