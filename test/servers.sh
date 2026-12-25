#!/bin/sh
# Linux in a container: test the command line tool, build both server modules,
# serve the corpus through nginx (plain and with gzip) and Apache, and compare
# every page with the output of the tool. Needs Docker and a network connection.
cd "$(dirname "$0")/.."
exec docker run --rm -i -v "$PWD":/src:ro debian:stable-slim sh -s <<'IN'
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null; apt-get install -y -qq gcc make libpcre2-dev zlib1g-dev curl ca-certificates apache2-dev apache2 >/dev/null 2>&1
mkdir -p /w/p && cd /w/p && cp -r /src/Makefile /src/src /src/tools /src/nginx /src/apache .
mkdir test && cp /src/test/cli.sh test/
(make -s CC=gcc build/flickschusterei build/checkasm-bench && cp build/flickschusterei /w/flick && sh test/cli.sh /w/flick && touch /w/cli.ok
 build/checkasm-bench
 for f in /src/test/corpus/*.html; do a=$(/w/flick -l max $f | md5sum); b=$(/w/flick -l max --cpu c --chunk 4096 $f | md5sum); [ "$a" = "$b" ] || echo MISMATCH $f; done; echo "linux heise: $(/w/flick -l max /src/test/corpus/heise.html | md5sum)") &
(sh apache/build.sh $(which apxs2 || which apxs) > /w/ap.log 2>&1 && echo "apache built" || tail -5 /w/ap.log) &
cd /w; curl -fsSL https://nginx.org/download/nginx-1.28.0.tar.gz | tar xz; cd nginx-1.28.0
./configure --with-compat --with-cc-opt=-O2 --add-dynamic-module=/w/p/nginx --prefix=/w/ngx >/w/c.log 2>&1 || { tail /w/c.log; exit 1; }
make -j4 > /w/m.log 2>&1 && make install >/dev/null 2>&1 || { grep 'error:' /w/m.log | head; exit 1; }
wait
mkdir -p /w/html; cp /src/test/corpus/*.html /w/html/; echo plain > /w/html/x.txt; chmod -R a+rX /w
cat > /w/n.conf <<C
load_module modules/ngx_http_flickschusterei_filter_module.so;
user root; events {}
http { types { text/html html; } access_log off;
 log_format flick '\$uri \$flickschusterei_bytes_in \$flickschusterei_bytes_out \$flickschusterei_saved \$flickschusterei_time_ms';
 server { listen 8080; root /w/html; flickschusterei on; flickschusterei_level max; output_buffers 2 16k;
  access_log /w/n.log flick if=\$flickschusterei_bytes_in; }
 server { listen 8083; root /w/html; flickschusterei on; flickschusterei_level standard; flickschusterei_lenient off;
  location / { flickschusterei_level max; } }
 server { listen 8084; root /w/html; flickschusterei on; flickschusterei_level max;
  flickschusterei_js off; flickschusterei_attr_js off; }
 server { listen 8085; root /w/html; flickschusterei on; flickschusterei_level max; flickschusterei_max_script_size 2k; }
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
Listen 8091
<IfModule !log_config_module>
LoadModule log_config_module /usr/lib/apache2/modules/mod_log_config.so
</IfModule>
LogFormat "%U %{flickschusterei-bytes-in}n %{flickschusterei-bytes-out}n %{flickschusterei-saved}n %{flickschusterei-time-ms}n" flick
<VirtualHost *:8090>
FlickschustereiLevel max
CustomLog /w/a.log flick "expr=-n note('flickschusterei-bytes-in')"
</VirtualHost>
<VirtualHost *:8091>
</VirtualHost>
Listen 8092
<VirtualHost *:8092>
FlickschustereiLevel max
FlickschustereiFeatures -js -attr_js
</VirtualHost>
C
apache2 -f /w/a.conf || cat /tmp/a.err; sleep 1
n=0; bad=0
for f in /w/html/*.html; do b=$(basename $f); r=$(/w/flick -l max $f | md5sum); d=$(/w/flick $f | md5sum); l=$(/w/flick -l max --disable lenient $f | md5sum); n=$((n+1))
 j=$(/w/flick -l max --disable js,attr-js $f | md5sum); m=$(/w/flick -l max --max-script 2048 $f | md5sum)
 for u in "http://localhost:8084/$b" "http://localhost:8092/$b"; do [ "$(curl -s $u | md5sum)" = "$j" ] || { echo "DIFF no JavaScript $u"; bad=$((bad+1)); }; done
 [ "$(curl -s http://localhost:8085/$b | md5sum)" = "$m" ] || { echo "DIFF max script $b"; bad=$((bad+1)); }
 for u in "http://localhost:8080/$b" "http://localhost:8090/$b"; do [ "$(curl -s $u | md5sum)" = "$r" ] || { echo "DIFF $u"; bad=$((bad+1)); }; done
 [ "$(curl -s --compressed http://localhost:8082/$b | md5sum)" = "$d" ] || { echo "DIFF gzip $b"; bad=$((bad+1)); }
 [ "$(curl -s http://localhost:8091/$b | md5sum)" = "$d" ] || { echo "DIFF Apache default $b"; bad=$((bad+1)); }
 [ "$(curl -s http://localhost:8083/$b | md5sum)" = "$l" ] || { echo "DIFF inherited $b"; bad=$((bad+1)); }
done; echo "nginx+gzip+apache: $n pages, $bad differ from the CLI"
# the log: one line for each minified page, with the sizes the tool gives and a time
for u in 8080 8090; do curl -s -o /dev/null http://localhost:$u/x.txt; done; sleep 1
for l in /w/n.log /w/a.log; do
 for f in /w/html/*.html; do b=$(basename $f)
  [ "$(grep "^/$b " $l | cut -d' ' -f2,3)" = "$(wc -c < $f) $(/w/flick -l max $f | wc -c)" ] || { echo "LOG sizes $l $b: $(grep "^/$b " $l)"; bad=$((bad+1)); }
 done
 [ "$(grep -c . $l)" = $n ] && [ "$(grep -cE '^/[^ ]+ [0-9]+ [0-9]+ -?[0-9]+\.[0-9] [0-9]+\.[0-9]{3}$' $l)" = $n ] || { echo "LOG lines $l"; cat $l; bad=$((bad+1)); }
 awk '{ t += $5 } END { exit !(t > 0) }' $l || { echo "LOG no time $l"; bad=$((bad+1)); }
 echo "log $l: $(grep '^/nyt' $l)"
done
[ $bad = 0 ] && [ -e /w/cli.ok ]
IN
