# halmos.gg web edge: the built frontend baked into nginx. The build stage
# checks formatting, runs the unit tests and type-checks, so an image is only
# produced from a passing tree. nginx config is bind-mounted by compose.

FROM node:20-alpine AS build
WORKDIR /app
ENV NPM_CONFIG_UPDATE_NOTIFIER=false
COPY package.json package-lock.json ./
RUN npm ci --no-audit --no-fund
COPY . .
RUN npm run format:check && npm test && npm run build

FROM nginx:1.28-alpine
COPY --from=build /app/dist /usr/share/nginx/html
