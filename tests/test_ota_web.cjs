const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const elements = new Map();
function element(id) {
  if (!elements.has(id)) elements.set(id, {
    value: '', textContent: '', disabled: false, files: [], childNodes: [],
    append() {}, appendChild() {}, removeChild() {},
  });
  return elements.get(id);
}
let xhr;
class Request {
  constructor() { xhr = this; this.upload = {}; this.headers = {}; }
  open(method, path) { this.method = method; this.path = path; }
  setRequestHeader(key, value) { this.headers[key] = value; }
  send(body) { this.body = body; }
}
const fixtures = {
  '/api/config': {host:'gateway', port:8080, token_set:true, ssid:'test'},
  '/api/cameras': {cameras:[]},
  '/api/ota': {version:'test', built:'today', max_bytes:4096},
};
const context = {
  document: {getElementById:element, createElement:()=>element('created')},
  fetch: async path => ({json:async()=>fixtures[path], text:async()=>'', headers:{get:()=>0}}),
  setTimeout() {}, location:{reload() {}}, XMLHttpRequest:Request,
};
vm.runInNewContext(fs.readFileSync(process.argv[2], 'utf8'), context);
setImmediate(() => {
  assert.equal(element('fwbutton').disabled, false);
  const file = {size:1024};
  element('fwfile').files = [file]; element('fwkey').value = 'secret';
  const submit = () => element('ota').onsubmit({preventDefault() {}});
  submit();
  assert.equal(xhr.method, 'POST'); assert.equal(xhr.path, '/api/ota');
  assert.equal(xhr.headers.Authorization, 'Bearer secret');
  assert.equal(xhr.headers['Content-Type'], 'application/octet-stream');
  assert.equal(xhr.body, file); assert.equal(element('fwbutton').disabled, true);
  const first = xhr; submit(); assert.equal(xhr, first); // no concurrent submission
  xhr.upload.onprogress({lengthComputable:true, loaded:512, total:1024});
  assert.equal(element('fwmsg').textContent, 'Uploading 50%');
  xhr.status = 401; xhr.responseText = 'Rejected'; xhr.onload();
  assert.equal(element('fwkey').value, ''); assert.equal(element('fwbutton').disabled, false);
  assert.equal(element('fwmsg').textContent, 'Rejected');
  element('fwkey').value = 'secret'; element('fwfile').files = [{size:4097}];
  submit(); assert.equal(xhr, first); // oversize rejected before HTTP
  element('fwfile').files = [file]; submit(); xhr.onerror();
  assert.equal(element('fwbutton').disabled, false);
  assert.match(element('fwmsg').textContent, /Connection lost/);
  submit(); xhr.status = 200; xhr.responseText = 'Rebooting'; xhr.onload();
  assert.equal(element('fwbutton').disabled, true);
  assert.equal(element('fwkey').value, '');
  console.log('OTA browser upload flow passed');
});
