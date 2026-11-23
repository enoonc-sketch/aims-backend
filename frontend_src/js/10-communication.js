// ===== Communication Center =====
// Each gateway object: {dbId (backend row id, or null for local-only demo
// rows), name, protocol, host, port, status, lastTest}
var gateways = [
  {dbId:null,name:'GW-001',protocol:'Modbus TCP',host:'192.168.1.100',port:502,status:'online',lastTest:null},
  {dbId:null,name:'GW-002',protocol:'OPC UA',host:'192.168.1.101',port:4840,status:'online',lastTest:null},
  {dbId:null,name:'GW-003',protocol:'MQTT',host:'192.168.1.102',port:1883,status:'warning',lastTest:null}
];

// Pull real gateway rows from the backend and, if reachable, replace the
// local demo rows — mirrors loadFromDatabase() for devices.
function loadGatewaysFromDatabase() {
  if (!aimsTokens().access) return;   // 未登录：不发受保护请求（同 loadFromDatabase）
  aimsFetch('/gateways?limit=200').then(function(rows) {
    if (!Array.isArray(rows)) return;
    gateways = rows.map(function(g) {
      return {
        dbId: g.id,
        name: g.name,
        protocol: g.protocol || '-',
        host: g.ip_address || '',
        port: g.port,
        status: g.status || 'offline',
        lastTest: null
      };
    });
    renderGateways();
  }).catch(function() { /* backend unreachable — keep demo gateways */ });
}

function renderGateways() {
  var tbody = document.getElementById('gwBody');
  tbody.innerHTML = '';
  gateways.forEach(function(g,i) {
    var sc = g.status==='online'?'tg':(g.status==='fault'?'tr':'tw');
    var lastTestHtml = '<span style="color:#999">-</span>';
    if (g.lastTest === 'testing') {
      lastTestHtml = '<span style="color:#999">Testing...</span>';
    } else if (g.lastTest) {
      var color = g.lastTest.success ? '#2e7d32' : '#c0392b';
      var icon = g.lastTest.success ? '✓' : '✗';
      var latency = (g.lastTest.latency_ms != null) ? (' ' + g.lastTest.latency_ms + 'ms') : '';
      lastTestHtml = '<span style="color:'+color+'" title="'+(g.lastTest.message||'').replace(/"/g,'&quot;')+'">'+icon+latency+'</span>';
    }
    tbody.innerHTML += '<tr><td>'+escHtml(g.name)+'</td><td>'+escHtml(g.protocol)+'</td><td>'+escHtml(g.host)+'</td><td>'+escHtml(g.port)+'</td>'
      + '<td><span class="tag '+sc+'">'+escHtml(g.status)+'</span></td>'
      + '<td>'+lastTestHtml+'</td>'
      + '<td><button class="btn btn-gray" onclick="testGateway('+Number(i)+')">Test</button> '
      + '<button class="btn btn-danger" onclick="removeGateway('+Number(i)+')">Delete</button></td></tr>';
  });
}

// Runs a real connectivity test (TCP handshake, or a genuine Modbus TCP
// probe for Modbus gateways) against the gateway's host/port via the
// backend, and reflects the result as the gateway's status. Gateways that
// are persisted (dbId set) use the per-gateway endpoint, which also writes
// status/last_heartbeat back to the DB row; local-only demo rows fall back
// to the generic ad-hoc test endpoint.
function testGateway(index) {
  var g = gateways[index];
  if (!g) return;
  g.lastTest = 'testing';
  renderGateways();
  var req = g.dbId
    ? aimsFetch('/gateways/' + g.dbId + '/test-connection', {method: 'POST', timeout: 6000})
    : aimsFetch('/communication/test', {
        method: 'POST',
        body: JSON.stringify({host: g.host, port: g.port, protocol: g.protocol, timeout: 3}),
        timeout: 6000
      });
  req.then(function(result) {
    g.lastTest = result;
    g.status = result.success ? 'online' : 'fault';
    renderGateways();
  }).catch(function(err) {
    g.lastTest = {success:false, latency_ms:null, message: 'Backend unreachable: ' + (err && err.message ? err.message : err)};
    renderGateways();
  });
}

function addGateway() {
  var name = prompt('Gateway name:');
  if (!name) return;
  var protocol = prompt('Protocol (Modbus TCP/OPC UA/MQTT):') || 'Modbus TCP';
  var host = prompt('Host IP:') || '192.168.1.100';
  var port = parseInt(prompt('Port:') || '502');
  var localRow = {dbId:null,name:name,protocol:protocol,host:host,port:port,status:'offline',lastTest:null};
  // Try to persist to the backend so it survives a refresh; if the backend
  // is unreachable (or rejects it, e.g. duplicate code), keep it local-only
  // like before.
  aimsFetch('/gateways', {
    method: 'POST',
    body: JSON.stringify({
      gateway_code: 'GW-' + Date.now(),
      name: name, protocol: protocol, ip_address: host, port: port
    }),
    timeout: 6000
  }).then(function(row) {
    localRow.dbId = row.id;
    localRow.status = row.status;
    // 安全报告 H-03：建网关时服务端只返回一次采集密钥明文（只存哈希），这里立即
    // 弹给操作员记下配到采集端；丢了就调 POST /gateways/{id}/rotate-ingest-key 轮换。
    if (row.ingest_key) {
      alert(L('Gateway ingest key (shown only once — copy it to the edge forwarder now):\n' + row.ingest_key,
              '网关采集密钥（只显示这一次，请立即记下并配到采集端）：\n' + row.ingest_key));
    }
    gateways.push(localRow);
    renderGateways();
  }).catch(function() {
    gateways.push(localRow);
    renderGateways();
  });
}

function removeGateway(index) {
  var g = gateways[index];
  if (!g || !confirm('Delete this gateway?')) return;
  if (g.dbId) {
    aimsFetch('/gateways/' + g.dbId, {method: 'DELETE', timeout: 6000})
      .then(function() { gateways.splice(index, 1); renderGateways(); })
      .catch(function() { gateways.splice(index, 1); renderGateways(); });
  } else {
    gateways.splice(index, 1);
    renderGateways();
  }
}

