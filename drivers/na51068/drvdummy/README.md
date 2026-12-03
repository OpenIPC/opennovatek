# open_drvdummy (vendor `drvdummy.ko`, three copies)

The boards ship three `drvdummy.ko` ("dummy sample driver", licence
"Proprietary"): `vos/dummy` (prints the size of a kwrap spinlock, depends
on kwrap), `hdal/dummy` and `hdal/comm/dummy` (identical, empty). They are
SDK build templates; no board script loads them. `open_drvdummy.ko`
stands in for all three: it loads and unloads and does nothing else.
