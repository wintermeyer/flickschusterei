#!/bin/sh
# Linux in a container: test the command line tool, build both server modules,
# serve the corpus through nginx (plain and with gzip) and Apache, and compare
# every page with the output of the tool. Needs Docker and a network connection.
cd "$(dirname "$0")/.."
exec docker run --rm -i -v "$PWD":/src:ro debian:stable-slim sh -s <<'IN'
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null; apt-get install -y -qq gcc make libpcre2-dev zlib1g-dev curl ca-certificates apache2-dev apache2 >/dev/null 2>&1
mkdir -p /w/p && cd /w/p && cp -r /src/src /src/tools /src/nginx /src/apache .
mkdir test && cp /src/test/cli.sh test/
(gcc -O2 -Wall -Wextra -o /w/flick src/flick.c src/flick_dsp.c src/aarch64/flick_neon.S tools/flickschusterei.c && sh test/cli.sh /w/flick && touch /w/cli.ok
 gcc -O2 -o /w/checkasm src/flick.c src/flick_dsp.c src/aarch64/flick_neon.S tools/checkasm.c; /w/checkasm
 for f in /src/test/corpus/*.html; do a=$(/w/flick $f | md5sum); b=$(/w/flick --cpu c --chunk 4096 $f | md5sum); [ "$a" = "$b" ] || echo MISMATCH $f; done; echo "linux aarch64 heise: $(/w/flick /src/test/corpus/heise.html | md5sum)") &
(sh apache/build.sh $(which apxs2 || which apxs) > /w/ap.log 2>&1 && echo "apache built" || tail -5 /w/ap.log) &
cd /w; curl -fsSL https://nginx.org/download/nginx-1.28.0.tar.gz | tar xz; cd nginx-1.28.0
./configure --with-compat --with-cc-opt=-O2 --add-dynamic-module=/w/p/nginx --prefix=/w/ngx >/w/c.log 2>&1 || { tail /w/c.log; exit 1; }
make -j4 > /w/m.log 2>&1 && make install >/dev/null 2>&1 || { grep -i error /w/m.log | head; exit 1; }
wait
mkdir -p /w/html; cp /src/test/corpus/*.html /w/html/; chmod -R a+rX /w
cat > /w/n.conf <<C
load_module modules/ngx_http_flickschusterei_filter_module.so;
user root; events {}
http { types { text/html html; } access_log off;
 server { listen 8080; root /w/html; flickschusterei on; output_buffers 2 16k; }
 server { listen 8082; root /w/html; flickschusterei on; gzip on; }
 server { listen 8081; root /w/html; } }
C
/w/ngx/sbin/nginx -c /w/n.conf
cp /w/p/apache/mod_flickschusterei.so /usr/lib/apache2/modules/ 2>/dev/null
cat > /w/a.conf <<C
ServerRoot /tmp
ServerName x
Listen 8090
PidFile /tmp/a.pid
ErrorLog /tmp/a.err
LoadModule mpm_event_module /usr/lib/apache2/modules/mod_mpm_event.so
LoadModule mime_module /usr/lib/apache2/modules/mod_mime.so
LoadModule authz_core_module /usr/lib/apache2/modules/mod_authz_core.so
LoadModule flickschusterei_module /usr/lib/apache2/modules/mod_flickschusterei.so
TypesConfig /etc/mime.types
DocumentRoot /w/html
Flickschusterei On
C
apache2 -f /w/a.conf || cat /tmp/a.err; sleep 1
n=0; bad=0
for f in /w/html/*.html; do b=$(basename $f); r=$(/w/flick $f | md5sum); n=$((n+1))
 for u in "http://localhost:8080/$b" "http://localhost:8090/$b"; do [ "$(curl -s $u | md5sum)" = "$r" ] || { echo "DIFF $u"; bad=$((bad+1)); }; done
 [ "$(curl -s --compressed http://localhost:8082/$b | md5sum)" = "$r" ] || { echo "DIFF gzip $b"; bad=$((bad+1)); }
done; echo "nginx+gzip+apache: $n pages, $bad differ from the CLI"
[ $bad = 0 ] && [ -e /w/cli.ok ]
IN
