# US news headlines

Reads the public feeds of NPR and PBS side by side, and shows each story once. To use other feeds, change `sources` and the grant. The headlines belong to their publishers; NPR offers its feeds for personal use.

```
factory run samples/headlines/main.fact --allow-net=feeds.npr.org,www.pbs.org -- 5
```
