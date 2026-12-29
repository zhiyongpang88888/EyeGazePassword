// md2html.js —— 极简 Markdown → 独立 HTML（带排版样式，供浏览器打印成 PDF）
// 用法: node md2html.js <input.md> <output.html> <docTitle>
const fs = require('fs');
const path = require('path');

const [, , inPath, outPath] = process.argv;

function esc(s) {
    return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
}
const imageCache = new Map();
function imageDataUri(src) {
    if (imageCache.has(src)) return imageCache.get(src);
    const abs = path.isAbsolute(src) ? src : path.resolve(path.dirname(inPath), src);
    const ext = path.extname(abs).toLowerCase();
    const mime = ext === '.png' ? 'image/png'
        : (ext === '.jpg' || ext === '.jpeg') ? 'image/jpeg'
        : ext === '.webp' ? 'image/webp'
        : 'application/octet-stream';
    const uri = 'data:' + mime + ';base64,' + fs.readFileSync(abs).toString('base64');
    imageCache.set(src, uri);
    return uri;
}
function inline(s) {
    const images = [];
    s = s.replace(/!\[([^\]]*)\]\(([^)]+)\)/g, (m, alt, src) => {
        const token = '\u0000IMG' + images.length + '\u0000';
        images.push('<img src="' + imageDataUri(src) + '" alt="' + esc(alt) + '"/>');
        return token;
    });
    let t = esc(s);
    t = t.replace(/`([^`]+)`/g, (m, c) => '<code>' + c + '</code>');
    t = t.replace(/\*\*([^*]+)\*\*/g, '<strong>$1</strong>');
    t = t.replace(/\[([^\]]+)\]\(([^)]+)\)/g, '<a href="$2">$1</a>');
    t = t.replace(/\u0000IMG(\d+)\u0000/g, (m, i) => images[Number(i)]);
    return t;
}

const src = fs.readFileSync(inPath, 'utf8').replace(/\r\n/g, '\n');
const lines = src.split('\n');

let html = [];
let i = 0;
let title = '';

function isTableRow(l) { return /^\s*\|/.test(l); }
function splitRow(l) {
    let t = l.trim();
    if (t.startsWith('|')) t = t.slice(1);
    if (t.endsWith('|')) t = t.slice(0, -1);
    return t.split('|').map(c => c.trim());
}
function isSep(l) { return /^\s*\|?[\s:|-]+\|[\s:|-]*$/.test(l) && /-/.test(l); }

while (i < lines.length) {
    const line = lines[i];

    // 代码块
    if (/^\s*```/.test(line)) {
        const lang = line.replace(/^\s*```/, '').trim();
        i++;
        const buf = [];
        while (i < lines.length && !/^\s*```/.test(lines[i])) { buf.push(lines[i]); i++; }
        i++;
        html.push('<pre' + (lang ? ' data-lang="' + esc(lang) + '"' : '') + '><code>' +
            esc(buf.join('\n')) + '</code></pre>');
        continue;
    }

    // 表格
    if (isTableRow(line) && i + 1 < lines.length && isSep(lines[i + 1])) {
        const head = splitRow(line);
        i += 2;
        const rows = [];
        while (i < lines.length && isTableRow(lines[i])) { rows.push(splitRow(lines[i])); i++; }
        html.push('<table><thead><tr>' +
            head.map(h => '<th>' + inline(h) + '</th>').join('') +
            '</tr></thead><tbody>' +
            rows.map(r => '<tr>' + r.map(c => '<td>' + inline(c) + '</td>').join('') + '</tr>').join('') +
            '</tbody></table>');
        continue;
    }

    // 标题
    let m = /^(#{1,6})\s+(.*)$/.exec(line);
    if (m) {
        const lv = m[1].length;
        if (lv === 1 && !title) title = m[2];
        html.push('<h' + lv + '>' + inline(m[2]) + '</h' + lv + '>');
        i++;
        continue;
    }

    // 分隔线
    if (/^\s*---+\s*$/.test(line)) { html.push('<hr/>'); i++; continue; }

    // 引用
    if (/^\s*>\s?/.test(line)) {
        const buf = [];
        while (i < lines.length && /^\s*>\s?/.test(lines[i])) {
            buf.push(lines[i].replace(/^\s*>\s?/, ''));
            i++;
        }
        html.push('<blockquote>' + inline(buf.join(' ')) + '</blockquote>');
        continue;
    }

    // 列表
    if (/^\s*([-*]|\d+\.)\s+/.test(line)) {
        const ordered = /^\s*\d+\.\s+/.test(line);
        const items = [];
        while (i < lines.length && /^\s*([-*]|\d+\.)\s+/.test(lines[i])) {
            items.push(lines[i].replace(/^\s*([-*]|\d+\.)\s+/, ''));
            i++;
        }
        const tag = ordered ? 'ol' : 'ul';
        html.push('<' + tag + '>' + items.map(t => '<li>' + inline(t) + '</li>').join('') + '</' + tag + '>');
        continue;
    }

    // 空行
    if (!line.trim()) { i++; continue; }

    // 段落
    const buf = [];
    while (i < lines.length && lines[i].trim() &&
           !/^\s*```/.test(lines[i]) && !/^#{1,6}\s/.test(lines[i]) &&
           !/^\s*([-*]|\d+\.)\s+/.test(lines[i]) && !/^\s*>\s?/.test(lines[i]) &&
           !isTableRow(lines[i]) && !/^\s*---+\s*$/.test(lines[i])) {
        buf.push(lines[i]);
        i++;
    }
    html.push('<p>' + inline(buf.join(' ')) + '</p>');
}

const css = `
  @page { size: A4; margin: 17mm 15mm 16mm 15mm; }
  * { -webkit-print-color-adjust: exact; print-color-adjust: exact; }
  body { font-family: "Microsoft YaHei", "微软雅黑", "Segoe UI", sans-serif;
         font-size: 10.5pt; line-height: 1.62; color: #1f2328; margin: 0; }
  h1 { font-size: 19pt; margin: 0 0 2mm 0; color: #12365f; letter-spacing: .5px; }
  h2 { font-size: 13pt; margin: 7mm 0 2.5mm 0; padding-left: 3mm;
       border-left: 4px solid #2a6ebb; color: #12365f; page-break-after: avoid; }
  h3 { font-size: 11pt; margin: 5mm 0 2mm 0; color: #1b4f8a; page-break-after: avoid; }
  h1 + h2 { border-left: none; padding-left: 0; font-size: 11.5pt; color: #444;
            margin-top: 0; font-weight: 500; }
  p { margin: 2mm 0; text-align: justify; }
  strong { color: #0b2a4a; }
  code { font-family: Consolas, "Courier New", monospace; font-size: 9.3pt;
         background: #f1f3f6; border-radius: 2px; padding: .5px 3px; color: #a3324b; }
  pre { background: #f7f8fa; border: 1px solid #e2e6ec; border-radius: 3px;
        padding: 2.5mm 3mm; margin: 2.5mm 0; white-space: pre-wrap; word-break: break-all;
        page-break-inside: avoid; }
  pre code { background: none; color: #24292f; font-size: 8.8pt; padding: 0; }
  table { border-collapse: collapse; width: 100%; margin: 2.5mm 0; font-size: 9.2pt; }
  img { max-width: 100%; height: auto; display: block; margin: 4mm auto 2mm auto;
        border: 1px solid #d7dee8; border-radius: 4px; }
  thead { display: table-header-group; }
  tr { page-break-inside: avoid; break-inside: avoid; }
  th, td { border: 1px solid #c7ced8; padding: 1.6mm 2.2mm; vertical-align: top; text-align: left; }
  th { background: #eaf1f9; color: #12365f; font-weight: 600; }
  tr:nth-child(even) td { background: #fafbfd; }
  blockquote { margin: 2.5mm 0; padding: 1.5mm 3mm; border-left: 3px solid #c9d2dd;
               background: #f8f9fb; color: #3d4657; }
  blockquote p { margin: 0; }
  ul, ol { margin: 2mm 0 2mm 0; padding-left: 6mm; }
  li { margin: .8mm 0; }
  hr { border: none; border-top: 1px solid #dfe4ea; margin: 5mm 0; }
  @media print { h2, h3 { break-after: avoid; } pre { break-inside: avoid; } }
`;

const doc = `<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8"/>
<title>${esc(process.argv[4] || title || 'report')}</title>
<style>${css}</style></head>
<body>
${html.join('\n')}
</body></html>`;

fs.writeFileSync(outPath, doc, 'utf8');
console.log('html bytes=' + doc.length + '  blocks=' + html.length);
