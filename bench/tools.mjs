// The other HTML minifiers and their settings: everything they can do without
// changing how a page looks or works.
import minifyHtml from '@minify-html/node';
import { minify as tdewolff } from '@tdewolff/minify';
import { minify as hmt } from 'html-minifier-terser';

const terser = {
  collapseWhitespace: true, removeComments: true, removeAttributeQuotes: true, removeOptionalTags: true,
  collapseBooleanAttributes: true, removeRedundantAttributes: true, removeScriptTypeAttributes: true,
  removeStyleLinkTypeAttributes: true, sortAttributes: true, continueOnParseError: true,
};
const cssJs = { ...terser, minifyCSS: true, minifyJS: true };
// React, Vue, Svelte and Knockout find their place in server-rendered HTML by
// comments like "<!---->", "<!--[-->" and "<!-- -->". A page without them does
// not hydrate, so they stay: the ones `comments safe` keeps, or all of them
// where a tool can only keep all or none.
const markers = [/^\S/, /^\s*$/, /^\s*-/, /^\s*\/?ko\b/];

export const htmlOnly = {
  'minify-html (html only)': (b) => minifyHtml.minify(b, { keep_comments: true }),
  'html-minifier-terser (html only)': (b) => hmt(b.toString(), { ...terser, ignoreCustomComments: markers }),
};
export const all = {
  'minify-html (+css +js)': (b) => minifyHtml.minify(b, { minify_css: true, minify_js: true, keep_comments: true }),
  'tdewolff/minify (+css +js)': (b) => tdewolff('text/html', b.toString(), { htmlKeepComments: true }),
  'html-minifier-terser (+css +js)': (b) => hmt(b.toString(), { ...cssJs, ignoreCustomComments: markers }),
};
// the same without any comment, as the tools do it when nobody tells them
export const noComments = {
  'minify-html (+css +js), no comments': (b) => minifyHtml.minify(b, { minify_css: true, minify_js: true }),
  'tdewolff/minify (+css +js), no comments': (b) => tdewolff('text/html', b.toString()),
  'html-minifier-terser (+css +js), no comments': (b) => hmt(b.toString(), cssJs),
};
