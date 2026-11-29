// ===== Table import (批量导入): shared by Devices/Communication/Data Analysis/
// Knowledge/Maintenance/Assets/Lab. Posts a CSV/Excel file as multipart form
// data — NOT via aimsFetch, which always forces a JSON Content-Type header
// that would break a multipart upload (the browser must set its own
// boundary-bearing Content-Type for FormData). `extraFields`, if given, is a
// plain object of extra form fields to send alongside the file (e.g.
// device_id for /analysis/import).
function aimsUpload(path, file, extraFields, _retried) {
  var fd = new FormData();
  fd.append('file', file);
  if (extraFields) {
    Object.keys(extraFields).forEach(function(k) { fd.append(k, extraFields[k]); });
  }
  var url = apiBase() + path;
  var opts = { method: 'POST', body: fd };
  var token = aimsTokens().access;
  var hadToken = !!token;   // 同 aimsFetch：只有登录过的 401 才弹全局失效提示
  if (token) opts.headers = { 'Authorization': 'Bearer ' + token };
  return fetch(url, opts).then(function(resp) {
    if (resp.status === 401 && !_retried && aimsTokens().refresh) {
      return aimsRefresh(token).then(function() {
        aimsScheduleRefresh();
        return aimsUpload(path, file, extraFields, true);
      }, function(e) {
        if (!aimsTokens().access) aimsSessionExpired(aimsExpiredMsg());
        if (e && (e.httpStatus === 401 || e.httpStatus === 403)) e.message = aimsExpiredMsg();
        throw e;
      });
    }
    return resp.json().catch(function(){ return {}; }).then(function(body) {
      if (!resp.ok) {
        var msg = aimsDetailText(body, resp.status);
        if (resp.status === 413) msg = tf('fileTooLargeServer', Math.round(AIMS_MAX_UPLOAD_BYTES / 1048576));
        else if (resp.status === 401) {
          msg = t('loginRequired');
          if (hadToken || _retried) aimsSessionExpired(aimsExpiredMsg());
        }
        else if (resp.status === 429) msg = t('tooManyRequests');
        // 1.0.14 修复：与 aimsFetch 同口径——403 且 detail 是
        // password_change_required（大小写不敏感）时弹改密窗、置标志，
        // 不然上传/导入的用户只看到一串英文错误、不知道要先改密码。
        else if (resp.status === 403 && body && /PASSWORD_CHANGE_REQUIRED/i.test(String(body.detail || ''))) {
          msg = t('forcePwdRequired');
          aimsSetMustChangePassword(true);
          aimsShowForcePwd();
          aimsRenderSession();
          aimsGoToChangePassword();
        }
        var e2 = new Error(msg); e2.httpStatus = resp.status; throw e2;
      }
      return body;
    });
  });
}

// ---- Pre-upload file check (mirrors the server's rules for instant feedback) ----
// The server remains the authority (extension, size, content sniffing, xlsx safety);
// this only spares the user a round trip and explains failures in plain words.
var AIMS_MAX_UPLOAD_BYTES = 20 * 1024 * 1024;
var AIMS_ALLOWED_EXTS = ['csv', 'xlsx', 'xls'];
function aimsPrecheckFile(file) {
  return new Promise(function(resolve) {
    if (!file) return resolve(t('fileNone'));
    var name = String(file.name || '');
    if (/[\\/]/.test(name) || /[\u0000-\u001f]/.test(name)) return resolve(t('fileBadName'));
    var m = /\.([A-Za-z0-9]+)$/.exec(name);
    var ext = m ? m[1].toLowerCase() : '';
    if (AIMS_ALLOWED_EXTS.indexOf(ext) < 0) {
      var hint = (ext === 'xlsm' || ext === 'xlsb') ? t('fileMacroHint') : '';
      return resolve(tf('fileBadType', ext, AIMS_ALLOWED_EXTS.join(', ')) + hint);
    }
    if (file.size === 0) return resolve(t('fileEmpty'));
    if (file.size > AIMS_MAX_UPLOAD_BYTES) {
      return resolve(tf('fileTooBig', (file.size / 1048576).toFixed(1), Math.round(AIMS_MAX_UPLOAD_BYTES / 1048576)));
    }
    var reader = new FileReader();
    reader.onerror = function() { resolve(t('fileUnreadable')); };
    reader.onload = function() {
      var b = new Uint8Array(reader.result);
      var isZip = b.length >= 4 && b[0] === 0x50 && b[1] === 0x4B && (b[2] === 0x03 || b[2] === 0x05);
      var isOle = b.length >= 8 && b[0] === 0xD0 && b[1] === 0xCF && b[2] === 0x11 && b[3] === 0xE0;
      if (ext === 'xlsx' && !isZip) return resolve(t('fileNotXlsx'));
      if (ext === 'xls' && !isOle) return resolve(t('fileNotXls'));
      if (ext === 'csv') {
        if (isZip || isOle) return resolve(t('fileCsvIsExcel'));
        for (var i = 0; i < b.length; i++) { if (b[i] === 0) return resolve(t('fileCsvBinary')); }
      }
      resolve(null);   // ok
    };
    reader.readAsArrayBuffer(file.slice(0, 4096));
  });
}

// Renders a TableImportResult (file_name/row_count/columns_detected/inserted/
// updated/skipped/warnings) into a status element after a batch import.
function renderImportResult(elId, result) {
  var el = document.getElementById(elId);
  if (!el) return;
  var cols = Object.keys(result.columns_detected || {}).map(function(k) {
    return escHtml(k) + '→"' + escHtml(result.columns_detected[k]) + '"';
  }).join(', ') || '-';
  var html = '<div class="alert-item alert-normal">'
    + '<strong>' + escHtml(result.file_name) + '</strong>'
    + escHtml(tf('importResult', result.row_count, result.inserted, result.updated || 0, result.skipped || 0))
    + '<div style="font-size:12px;color:#666;margin-top:4px">' + escHtml(t('importCols')) + cols + '</div>';
  if (result.warnings && result.warnings.length) {
    html += '<div style="font-size:12px;color:#c07a00;margin-top:4px">'
      + result.warnings.slice(0, 8).map(escHtml).join('<br>') + '</div>';
  }
  html += '</div>';
  el.innerHTML = html;
}

function renderImportError(elId, err) {
  var el = document.getElementById(elId);
  if (!el) return;
  el.innerHTML = '<div class="alert-item alert-critical">' + t('importFailed') + escHtml(err && err.message ? err.message : String(err)) + '</div>';
}

// Generic handler wired to an <input type=file>: uploads to `path` (plus
// optional extraFields from a getter function), shows the result in
// `statusElId`, then calls `onDone(result)` (e.g. to reload a table) on
// success. Resets the input afterward so re-selecting the same file re-fires
// onchange.
function handleTableImport(input, path, statusElId, extraFieldsFn, onDone) {
  var file = input.files[0];
  if (!file) return;
  var el = document.getElementById(statusElId);
  if (el) el.innerHTML = '<div class="alert-item alert-normal">' + tf('importing', escHtml(file.name)) + '</div>';
  var extra = extraFieldsFn ? extraFieldsFn() : null;
  if (extra === false) { input.value = ''; return; } // extraFieldsFn can veto (e.g. no device selected)
  aimsPrecheckFile(file).then(function(problem) {
    if (problem) throw new Error(problem);
    return aimsUpload(path, file, extra);
  }).then(function(result) {
    renderImportResult(statusElId, result);
    if (onDone) onDone(result);
  }).catch(function(err) {
    renderImportError(statusElId, err);
  }).finally(function() {
    input.value = '';
  });
}

