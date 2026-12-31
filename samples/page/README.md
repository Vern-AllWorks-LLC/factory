# Notes to a web page

Turns a text file into HTML. `html.escape` keeps the notes from adding code to the page. Take one away and the security scan reports it.

```
factory run samples/page/main.fact --allow-read=docs --allow-write=docs -- notes.txt notes.html
```
