const http = require("http");
const fs = require("fs");
const path = require("path");

const ROOT = path.resolve(__dirname, "..", "out");
const TYPES = {
  ".img": "application/octet-stream",
  ".apk": "application/octet-stream",
  ".gz": "application/gzip",
  ".txt": "text/plain; charset=utf-8",
  ".json": "application/json",
  ".c": "text/plain; charset=utf-8",
};

http
  .createServer((req, res) => {
    const urlPath = decodeURIComponent((req.url || "/").split("?")[0]);
    const file = path.resolve(ROOT, "." + urlPath);
    if (!file.startsWith(ROOT + path.sep)) {
      res.writeHead(403);
      return res.end("403");
    }
    fs.stat(file, (err, st) => {
      if (err || !st.isFile()) {
        res.writeHead(404, { "Content-Type": "text/plain" });
        return res.end("404");
      }
      res.writeHead(200, {
        "Content-Length": st.size,
        "Content-Type": TYPES[path.extname(file)] || "application/octet-stream",
      });
      fs.createReadStream(file).pipe(res);
    });
  })
  .listen(8000, "0.0.0.0", () => {
    console.log("serving " + ROOT + " on http://0.0.0.0:8000/");
  });
