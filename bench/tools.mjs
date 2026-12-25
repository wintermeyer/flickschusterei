// The other HTML minifiers and their settings: everything they can do without
// changing how a page looks.
import minifyHtml from '@minify-html/node';
import { minify as tdewolff } from '@tdewolff/minify';
import { minify as hmt } from 'html-minifier-terser';

const terser = {
  collapseWhitespace: true, removeComments: true, removeAttributeQuotes: true, removeOptionalTags: true,
  collapseBooleanAttributes: true, removeRedundantAttributes: true, removeScriptTypeAttributes: true,
  removeStyleLinkTypeAttributes: true, sortAttributes: true, continueOnParseError: true,
};
export const htmlOnly = {
  'minify-html (html only)': (b) => minifyHtml.minify(b, {}),
  'html-minifier-terser (html only)': (b) => hmt(b.toString(), terser),
};
export const all = {
  'minify-html (+css +js)': (b) => minifyHtml.minify(b, { minify_css: true, minify_js: true }),
  'tdewolff/minify (+css +js)': (b) => tdewolff('text/html', b.toString()),
  'html-minifier-terser (+css +js)': (b) => hmt(b.toString(), { ...terser, minifyCSS: true, minifyJS: true }),
};
