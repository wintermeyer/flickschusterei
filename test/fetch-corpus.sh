#!/bin/sh
# Download real pages to test against. They are third-party content and stay
# out of the repository (test/corpus is git-ignored). nytimes.com turns scripts
# away, so that page comes from the Internet Archive; id_ asks for the bytes as
# the server sent them.
set -u
cd "$(dirname "$0")" && mkdir -p corpus && cd corpus
while read -r name url; do
  [ -s "$name.html" ] && continue
  curl -sL --compressed --max-time 30 -A "Mozilla/5.0 (X11; Linux x86_64) corpus-fetch" \
    -o "$name.html" "$url" || rm -f "$name.html"
done <<LIST
wikipedia-de https://de.wikipedia.org/wiki/Hypertext_Markup_Language
wikipedia-en https://en.wikipedia.org/wiki/Nginx
github https://github.com/nginx/nginx
hn https://news.ycombinator.com/
heise https://www.heise.de/
spiegel https://www.spiegel.de/
tagesschau https://www.tagesschau.de/
zeit https://www.zeit.de/index
mdn https://developer.mozilla.org/en-US/docs/Web/HTML/Element/script
stackoverflow https://stackoverflow.com/questions/1732348/regex-match-open-tags-except-xhtml-self-contained-tags
bbc https://www.bbc.com/news
rails https://rubyonrails.org/
railsguides https://guides.rubyonrails.org/getting_started.html
php https://www.php.net/manual/en/function.htmlspecialchars.php
wordpress https://wordpress.org/
apple https://www.apple.com/
react https://react.dev/learn
vue https://vuejs.org/guide/introduction.html
svelte https://svelte.dev/docs/svelte/overview
nuxt https://nuxt.com/
hexdocs https://hexdocs.pm/phoenix/overview.html
phoenix https://www.phoenixframework.org/
elixir https://elixir-lang.org/
whatwg https://html.spec.whatwg.org/multipage/syntax.html
nginx https://nginx.org/en/docs/http/ngx_http_core_module.html
apache https://httpd.apache.org/docs/2.4/mod/core.html
python https://docs.python.org/3/library/re.html
angular https://angular.dev/overview
astro https://astro.build/
gov https://www.bundesregierung.de/breg-de
nyt https://web.archive.org/web/20261103143613id_/https://www.nytimes.com/
LIST
ls -l | wc -l
