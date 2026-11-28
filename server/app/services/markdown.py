"""Tiny, safe Markdown subset renderer for the docs pages (escapes all HTML first)."""
import re
from markupsafe import Markup, escape

_inline_code = re.compile(r"`([^`]+)`")
_bold = re.compile(r"\*\*([^*]+)\*\*")
_link = re.compile(r"\[([^\]]+)\]\((https?://[^)\s]+|/[^)\s]*|#[^)\s]*)\)")


def _inline(s):
    s = str(escape(s))
    s = _inline_code.sub(r"<code>\1</code>", s)
    s = _bold.sub(r"<strong>\1</strong>", s)
    s = _link.sub(r'<a href="\2">\1</a>', s)
    return s


def render(md):
    out, lines, i = [], md.splitlines(), 0
    while i < len(lines):
        line = lines[i]
        if line.startswith("```"):
            i += 1
            buf = []
            while i < len(lines) and not lines[i].startswith("```"):
                buf.append(lines[i]); i += 1
            out.append("<pre><code>%s</code></pre>" % escape("\n".join(buf)))
            i += 1
        elif re.match(r"^#{1,4} ", line):
            n = len(line.split(" ")[0])
            slug = re.sub(r"[^a-z0-9]+", "-", line[n + 1:].lower()).strip("-")
            out.append('<h%d id="%s">%s</h%d>' % (n, slug, _inline(line[n + 1:]), n))
            i += 1
        elif line.startswith("|") and i + 1 < len(lines) and re.match(r"^\|[\s:|-]+\|$", lines[i + 1]):
            head = [c.strip() for c in line.strip("|").split("|")]
            i += 2
            rows = []
            while i < len(lines) and lines[i].startswith("|"):
                rows.append([c.strip() for c in lines[i].strip("|").split("|")]); i += 1
            t = "<div class='scroll'><table><thead><tr>%s</tr></thead><tbody>" % "".join("<th>%s</th>" % _inline(c) for c in head)
            for r in rows:
                t += "<tr>%s</tr>" % "".join("<td>%s</td>" % _inline(c) for c in r)
            out.append(t + "</tbody></table></div>")
        elif re.match(r"^\s*[-*] ", line):
            items = []
            while i < len(lines) and re.match(r"^\s*[-*] ", lines[i]):
                items.append("<li>%s</li>" % _inline(re.sub(r"^\s*[-*] ", "", lines[i]))); i += 1
            out.append("<ul>%s</ul>" % "".join(items))
        elif re.match(r"^\d+\. ", line):
            items = []
            while i < len(lines) and re.match(r"^\d+\. ", lines[i]):
                items.append("<li>%s</li>" % _inline(re.sub(r"^\d+\. ", "", lines[i]))); i += 1
            out.append("<ol>%s</ol>" % "".join(items))
        elif not line.strip():
            i += 1
        else:
            buf = []
            while i < len(lines) and lines[i].strip() and not re.match(r"^(#{1,4} |```|\s*[-*] |\d+\. |\|)", lines[i]):
                buf.append(lines[i]); i += 1
            out.append("<p>%s</p>" % _inline(" ".join(buf)))
    return Markup("\n".join(out))
