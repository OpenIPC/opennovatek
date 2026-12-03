# open_drvdump (vendor `hdal/comm/drvdump/drvdump.ko`)

Binds `"nvt,nvt_drvdump"` (`drvdump@0`, no registers) and creates
`/proc/nvt_info/drvdump/info`, which logs `####### DRVDUMP ######` when
read and returns nothing: an empty hook of the SDK. No board loads it, and
it exports nothing. Unlike the vendor's, the entries are removed on unload.
