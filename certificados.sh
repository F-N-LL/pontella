#!/bin/bash
# Crea la pareja de certificados: uno para Arch y otro para el PC. La clave que los firma se tira: no se pueden hacer más.
set -e; umask 077
D=~/.config/tahoe/puente; mkdir -p "$D/pc"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; cd "$T"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 7300 -subj "/CN=tahoe-puente-ca" -keyout ca.key -out ca.pem 2>/dev/null
for q in arch pc; do
  openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj "/CN=tahoe-puente-$q" -keyout $q.key -out $q.csr 2>/dev/null
  printf 'subjectAltName=DNS:tahoe-puente-%s\nextendedKeyUsage=%s\n' $q $([ $q = arch ] && echo serverAuth || echo clientAuth) > $q.ext
  openssl x509 -req -in $q.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 7300 -extfile $q.ext -out $q.pem 2>/dev/null
done
cp ca.pem arch.pem arch.key "$D/"; cp ca.pem pc.pem pc.key "$D/pc/"; echo "certificados en $D"
