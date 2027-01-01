# IPC contract (v1)

Transport: WebView2 `postMessage` strings (UTF-8 JSON). Types: `src/ipc/contract.ts`. Handler: `native/src/core/controller.cpp`.

```
request   {"v":1,"id":7,"method":"jobs.add","params":{...}}
response  {"v":1,"id":7,"ok":true,"result":{...}}
          {"v":1,"id":7,"ok":false,"error":{"code":"not_registered","message":"..."}}
event     {"v":1,"event":"state","data":{...}}
```
Error codes: `not_registered`, `already_registered`, `error`.
Until a profile exists only `app.bootstrap` and `profile.register` are accepted.

| Method | Params | Result / effect |
|---|---|---|
| app.bootstrap | – | registered, profile, host{native,version,backdropMode}, settings, state |
| profile.register | username (2–64) | one-time profile `{registered,username,localId,createdAt}` |
| settings.save | settings | settings, warnings[], backdropMode |
| jobs.inspect | url | `kind:direct` (filename,size,resumable,category) or `kind:media` (title,duration,thumbnail,videoHeights,audioFormats) |
| jobs.add | url,kind,filename,category,queue(0-2),startNow,mode,height,container,audioFormat,size | new job |
| jobs.resume / pause / stop | ids[] | pause and stop both keep partial data |
| jobs.stopAll | – | stops everything, halts queue |
| jobs.delete | ids[], deleteFiles | removes entries and temp data |
| jobs.deleteCompleted | deleteFiles | |
| jobs.setQueue | ids[], queue | 0 = none |
| jobs.redownload | ids[] | restart from zero |
| jobs.open / reveal | id | shell open / select in Explorer |
| queue.start / stop | – | start dials RAS first if enabled |
| tools.status | – | found/version for yt-dlp, ffmpeg, deno |
| proxy.test | proxy | ms, bytes (real request to testUrl) |
| net.adapters | – | RAS entries, tunnel adapters |
| dialup.connect / disconnect | entry | |
| dialog.pickFolder / pickFile | current | path |

| Event | Data |
|---|---|
| state | jobs[], queueRunning, stats{speed B/s, freeBytes, blocked} |
| clipboard.suggestion | url (suggestion only) |
| ui.command | command:"addUrl", url? (tray, hotkey, balloon) |
| notice | level, message |

Job status: `waiting → downloading → (processing) → completed`, plus `paused`, `stopped`, `error`.

Secrets: passwords are stored DPAPI-encrypted and sent to the UI as `••••••`; sending the mask back keeps the stored value.

## DOM hooks
`#btn-add-url #btn-resume #btn-stop #btn-stop-all #btn-delete #btn-delete-completed #btn-options #btn-queue-start #btn-queue-stop
#speed-readout #btn-appearance #search-input #downloads-table [data-category] #url-input #media-preview #btn-download-now #btn-add-later`
Animation classes: `.icon-plus`, `.trash-lid`, `.icon-gear` (src/index.css).
