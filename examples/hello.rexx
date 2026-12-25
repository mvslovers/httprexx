/* hello.rexx - HTTPREXX direct-execution sample.
   The SAY output is the HTTP response body. The whole query string
   reaches the program via PARSE ARG (e.g. name=Mike&x=1), so the
   program takes the parameter "name" out of it and escapes the value
   before writing it into HTML. %xx and + are not decoded. */
parse arg query
parse value '&' || query with '&name=' name '&'
if name = '' then name = 'World'
html = ''
do i = 1 to length(name)
  c = substr(name, i, 1)
  select
    when c == '&' then c = '&amp;'
    when c == '<' then c = '&lt;'
    when c == '>' then c = '&gt;'
    when c == '"' then c = '&quot;'
    otherwise nop
  end
  html = html || c
end
say '<html><body>'
say '<h1>Hello, ' || html || '!</h1>'
say '<p>Rendered by a .rexx script under HTTPREXX.</p>'
say '</body></html>'
