#!/usr/bin/env bash
# Only public evidence leaves this GitHub-hosted job. A branch signature cannot
# authorize a tag: the exact workflow/ref is part of the Fulcio certificate.
set -euo pipefail
umask 077
[[ "$GITHUB_REPOSITORY" == DementreX/Dementre-Store-PS4 && "$GITHUB_EVENT_NAME" == push && "$GITHUB_REF_TYPE" == tag ]]
identity="https://github.com/$GITHUB_REPOSITORY/.github/workflows/orbis-probe.yml@$GITHUB_REF"
work=$(mktemp -d "$RUNNER_TEMP/sign.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
cd "$1"
test -s dementre-update.json
curl -fsSL --retry 3 --proto '=https' --proto-redir '=https' \
  https://github.com/sigstore/cosign/releases/download/v3.1.7/cosign-linux-amd64 -o "$work/cosign"
echo "51c91de4d1a42872db0067b48518175e8cb08f6c1d53c21bdc8cb1c552f53afe  $work/cosign" | sha256sum -c -
chmod 700 "$work/cosign"
openssl genpkey -algorithm ED25519 -out "$work/key"
openssl pkey -in "$work/key" -pubout -outform DER -out "$work/public"
openssl pkeyutl -sign -inkey "$work/key" -rawin -in dementre-update.json -out "$work/raw"
rm -f -- "$work/key"
test "$(wc -c < "$work/raw")" -eq 64
test "$(wc -c < "$work/public")" -eq 44
openssl pkeyutl -verify -pubin -inkey "$work/public" -keyform DER -rawin -in dementre-update.json -sigfile "$work/raw"
cat "$work/raw" "$work/public" dementre-update.json > "$work/subject"
"$work/cosign" sign-blob --yes --bundle "$work/bundle" "$work/subject"
"$work/cosign" verify-blob --bundle "$work/bundle" --certificate-identity "$identity" \
  --certificate-oidc-issuer https://token.actions.githubusercontent.com "$work/subject"
cat "$work/raw" "$work/public" "$work/bundle" > dementre-update.sig
test "$(wc -c < dementre-update.sig)" -le 65536
