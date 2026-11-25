// AIMS Qt frontend — pages implementation, part 1: helpers, PageBase,
// Dashboard, Devices, Communication.
#include "pages.h"

#include <QChart>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPieSeries>
#include <QSpinBox>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtMath>

namespace aims {

QString jstr(const QJsonObject &o, const char *key, const QString &fallback) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isString()) return v.toString();
    if (v.isDouble()) return jnum(o, key);
    if (v.isBool()) return v.toBool() ? QStringLiteral("是") : QStringLiteral("否");
    if (v.isNull() || v.isUndefined()) return fallback;
    return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact));
}

QString jnum(const QJsonObject &o, const char *key) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (d == qRound(d) && qAbs(d) < 1e15) return QString::number(static_cast<qlonglong>(d));
        return QString::number(d, 'g', 6);
    }
    return jstr(o, key);
}

bool jbool(const QJsonObject &o, const char *key) {
    return o.value(QLatin1String(key)).toBool(false);
}

QJsonArray jarr(const ApiResult &r) {
    if (r.isArray) return r.array;
    const QJsonValue items = r.json.value(QStringLiteral("items"));
    if (items.isArray()) return items.toArray();
    const QJsonValue data = r.json.value(QStringLiteral("data"));
    if (data.isArray()) return data.toArray();
    if (!r.json.isEmpty()) return QJsonArray{r.json};
    return {};
}

bool runForm(QWidget *parent, const QString &title,
             const QList<FormField> &fields, QJsonObject &out) {
    QDialog dlg(parent);
    dlg.setWindowTitle(title);
    auto *layout = new QFormLayout(&dlg);
    struct Ctl { QString key, kind; QWidget *w; };
    QList<Ctl> ctls;
    for (const FormField &f : fields) {
        QWidget *w = nullptr;
        if (f.kind == "combo") {
            auto *c = new QComboBox(&dlg);
            c->addItems(f.options);
            c->setCurrentText(f.value);
            w = c;
        } else if (f.kind == "int") {
            auto *s = new QSpinBox(&dlg);
            s->setRange(-1000000000, 1000000000);
            s->setValue(f.value.toInt());
            w = s;
        } else if (f.kind == "double") {
            auto *s = new QDoubleSpinBox(&dlg);
            s->setRange(-1e12, 1e12);
            s->setDecimals(4);
            s->setValue(f.value.toDouble());
            w = s;
        } else if (f.kind == "bool") {
            auto *c = new QComboBox(&dlg);
            c->addItems({"false", "true"});
            c->setCurrentText(f.value == "true" ? "true" : "false");
            w = c;
        } else if (f.kind == "text") {
            auto *t = new QTextEdit(&dlg);
            t->setPlainText(f.value);
            t->setMinimumHeight(120);
            w = t;
        } else {
            auto *e = new QLineEdit(&dlg);
            e->setText(f.value);
            if (f.kind == "password") e->setEchoMode(QLineEdit::Password);
            w = e;
        }
        layout->addRow(f.label, w);
        ctls.push_back({f.key, f.kind, w});
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return false;
    for (const Ctl &c : ctls) {
        if (c.kind == "combo") out[c.key] = qobject_cast<QComboBox*>(c.w)->currentText();
        else if (c.kind == "int") out[c.key] = qobject_cast<QSpinBox*>(c.w)->value();
        else if (c.kind == "double") out[c.key] = qobject_cast<QDoubleSpinBox*>(c.w)->value();
        else if (c.kind == "bool") out[c.key] = qobject_cast<QComboBox*>(c.w)->currentText() == "true";
        else if (c.kind == "text") out[c.key] = qobject_cast<QTextEdit*>(c.w)->toPlainText();
        else out[c.key] = qobject_cast<QLineEdit*>(c.w)->text();
    }
    return true;
}

// ---- PageBase ---------------------------------------------------------------
PageBase::PageBase(ApiClient *api, QWidget *parent) : QWidget(parent), api_(api) {
    new QVBoxLayout(this);
}

QTableWidget *PageBase::makeTable(const QStringList &headers) {
    auto *t = new QTableWidget(this);
    t->setColumnCount(headers.size());
    t->setHorizontalHeaderLabels(headers);
    t->horizontalHeader()->setStretchLastSection(true);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout()->addWidget(t);
    return t;
}

void PageBase::fillTable(QTableWidget *t, const QJsonArray &rows,
                         const QStringList &keys) {
    t->setRowCount(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const QJsonObject o = rows[i].toObject();
        for (int j = 0; j < keys.size(); ++j) {
            const QByteArray key = keys[j].toLatin1();
            const QJsonValue v = o.value(QString::fromLatin1(key));
            QString text;
            if (v.isBool()) text = v.toBool() ? QStringLiteral("是") : QStringLiteral("否");
            else if (v.isDouble()) text = jnum(o, key.constData());
            else text = jstr(o, key.constData());
            t->setItem(i, j, new QTableWidgetItem(text));
        }
    }
}

void PageBase::showError(const ApiResult &r) {
    QMessageBox::warning(this, QStringLiteral("请求失败"),
                         r.error.isEmpty() ? QStringLiteral("未知错误") : r.error);
}

void PageBase::showInfo(const QString &msg) {
    QMessageBox::information(this, QStringLiteral("AIMS"), msg);
}

bool PageBase::confirmDlg(const QString &msg) {
    return QMessageBox::question(this, QStringLiteral("确认"), msg) == QMessageBox::Yes;
}

QString PageBase::pickOpenFile(const QString &filter) {
    return QFileDialog::getOpenFileName(this, QStringLiteral("选择文件"), {}, filter);
}

bool PageBase::saveDownload(const ApiResult &r, const QString &suggestedName) {
    if (!r.ok) { showError(r); return false; }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存文件"), suggestedName);
    if (path.isEmpty()) return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(r.raw) != r.raw.size()) {
        showError(ApiResult{false, 0, {}, {}, false, {}, QStringLiteral("写文件失败")});
        return false;
    }
    showInfo(QStringLiteral("已保存：%1").arg(path));
    return true;
}

QPushButton *PageBase::btn(const QString &text, const char *) {
    auto *b = new QPushButton(text, this);
    return b;
}

void PageBase::loadDevicesInto(QComboBox *box) {
    box->clear();
    const ApiResult r = api_->get("/devices?limit=200");
    if (!r.ok) return;
    for (const QJsonValue &v : jarr(r)) {
        const QJsonObject o = v.toObject();
        box->addItem(QStringLiteral("%1（%2）").arg(jstr(o, "name"), jstr(o, "device_code")),
                     jstr(o, "id"));
    }
}

static QHBoxLayout *toolbar(PageBase *page, const QList<QPushButton*> &buttons) {
    auto *h = new QHBoxLayout();
    for (QPushButton *b : buttons) h->addWidget(b);
    h->addStretch();
    page->layout()->addItem(h);
    return h;
}

static int selectedId(QTableWidget *t, int idCol = 0) {
    const int row = t->currentRow();
    if (row < 0) return -1;
    return t->item(row, idCol) ? t->item(row, idCol)->text().toInt() : -1;
}

// ---- Dashboard ---------------------------------------------------------------
DashboardPage::DashboardPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("仪表盘");
    auto *h = new QHBoxLayout();
    kpiTotal_ = new QLabel(this); kpiOnline_ = new QLabel(this);
    kpiFault_ = new QLabel(this); kpiAlarms_ = new QLabel(this); kpiWo_ = new QLabel(this);
    for (QLabel *l : {kpiTotal_, kpiOnline_, kpiFault_, kpiAlarms_, kpiWo_}) {
        l->setFrameStyle(QFrame::Panel | QFrame::Raised);
        l->setMinimumWidth(140);
        h->addWidget(l);
    }
    layout()->addItem(h);
    pieView_ = new QChartView(this);
    pieView_->setMinimumHeight(240);
    layout()->addWidget(pieView_);
    table_ = makeTable({"ID", "设备编码", "名称", "协议", "状态", "健康分", "位置"});
    auto *bRefresh = btn(QStringLiteral("刷新"));
    auto *bExport = btn(QStringLiteral("导出 CSV"));
    connect(bRefresh, &QPushButton::clicked, this, &DashboardPage::refresh);
    connect(bExport, &QPushButton::clicked, this, &DashboardPage::exportCsv);
    toolbar(this, {bRefresh, bExport});
    timer_ = new QTimer(this);
    timer_->setInterval(30000);  // dashboard: 30 s poll (web page: manual only)
    connect(timer_, &QTimer::timeout, this, &DashboardPage::refresh);
}

void DashboardPage::onEnter() { refresh(); timer_->start(); }
void DashboardPage::onLeave() { timer_->stop(); }

void DashboardPage::refresh() {
    const ApiResult s = api_->get("/dashboard/stats");
    if (s.ok) {
        const QJsonObject o = s.json;
        kpiTotal_->setText(QStringLiteral("设备总数：%1").arg(jnum(o, "total_devices")));
        kpiOnline_->setText(QStringLiteral("在线：%1").arg(jnum(o, "online_devices")));
        kpiFault_->setText(QStringLiteral("故障：%1").arg(jnum(o, "fault_devices")));
        kpiAlarms_->setText(QStringLiteral("今日报警：%1").arg(jnum(o, "alarms_today")));
        kpiWo_->setText(QStringLiteral("待处理工单：%1").arg(jnum(o, "open_work_orders")));
        auto *series = new QPieSeries();
        series->append(QStringLiteral("在线"), jnum(o, "online_devices").toDouble());
        series->append(QStringLiteral("告警"), jnum(o, "warning_devices").toDouble());
        series->append(QStringLiteral("故障"), jnum(o, "fault_devices").toDouble());
        const double total = jnum(o, "total_devices").toDouble();
        const double offline = total - jnum(o, "online_devices").toDouble()
            - jnum(o, "warning_devices").toDouble() - jnum(o, "fault_devices").toDouble();
        if (offline > 0) series->append(QStringLiteral("离线"), offline);
        auto *chart = new QChart();
        chart->addSeries(series);
        chart->setTitle(QStringLiteral("设备状态分布"));
        pieView_->setChart(chart);
    }
    const ApiResult d = api_->get("/devices?limit=200");
    if (d.ok) fillTable(table_, jarr(d),
                        {"id", "device_code", "name", "protocol", "status", "health_score", "location"});
    else if (!s.ok) showError(d);
}

void DashboardPage::exportCsv() {
    QString csv = QStringLiteral("ID,Name,Model,Protocol,Status,Health\n");
    const ApiResult d = api_->get("/devices?limit=200");
    if (!d.ok) { showError(d); return; }
    for (const QJsonValue &v : jarr(d)) {
        const QJsonObject o = v.toObject();
        csv += QStringLiteral("%1,%2,%3,%4,%5,%6\n")
                   .arg(jstr(o, "id"), jstr(o, "name"), jstr(o, "model_id"),
                        jstr(o, "protocol"), jstr(o, "status"), jstr(o, "health_score"));
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存 CSV"), QStringLiteral("devices_export.csv"), "CSV (*.csv)");
    if (path.isEmpty()) return;
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(csv.toUtf8());
}

// ---- Devices -----------------------------------------------------------------
DevicePage::DevicePage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("设备管理");
    filter_ = new QLineEdit(this);
    filter_->setPlaceholderText(QStringLiteral("搜索设备…"));
    layout()->addWidget(filter_);
    connect(filter_, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (int i = 0; i < table_->rowCount(); ++i) {
            bool show = text.isEmpty();
            for (int j = 0; j < table_->columnCount(); ++j) {
                const auto *it = table_->item(i, j);
                if (it && it->text().contains(text, Qt::CaseInsensitive)) { show = true; break; }
            }
            table_->setRowHidden(i, !show);
        }
    });
    table_ = makeTable({"ID", "设备编码", "名称", "协议", "位置", "状态", "健康分", "IP"});
    auto *bAdd = btn(QStringLiteral("新增设备"));
    auto *bEdit = btn(QStringLiteral("编辑"));
    auto *bDel = btn(QStringLiteral("删除"));
    auto *bTest = btn(QStringLiteral("测试连接"));
    auto *bImp = btn(QStringLiteral("批量导入"));
    auto *bTag = btn(QStringLiteral("导入 TAG"));
    auto *bTpl = btn(QStringLiteral("下载导入模板"));
    auto *bTagTpl = btn(QStringLiteral("下载 TAG 模板"));
    auto *bRef = btn(QStringLiteral("刷新"));
    connect(bAdd, &QPushButton::clicked, this, &DevicePage::addDevice);
    connect(bEdit, &QPushButton::clicked, this, &DevicePage::editDevice);
    connect(bDel, &QPushButton::clicked, this, &DevicePage::deleteDevice);
    connect(bTest, &QPushButton::clicked, this, &DevicePage::testConnection);
    connect(bImp, &QPushButton::clicked, this, &DevicePage::importDevices);
    connect(bTag, &QPushButton::clicked, this, &DevicePage::importTags);
    connect(bTpl, &QPushButton::clicked, this, [this] {
        downloadTemplate("/devices/import/template", "devices_import_template.xlsx"); });
    connect(bTagTpl, &QPushButton::clicked, this, [this] {
        downloadTemplate("/devices/tags/import/template", "tags_import_template.xlsx"); });
    connect(bRef, &QPushButton::clicked, this, &DevicePage::refresh);
    toolbar(this, {bAdd, bEdit, bDel, bTest, bImp, bTag, bTpl, bTagTpl, bRef});
}

void DevicePage::onEnter() { refresh(); }

void DevicePage::refresh() {
    const ApiResult r = api_->get("/devices?limit=200");
    if (!r.ok) { showError(r); return; }
    fillTable(table_, jarr(r),
              {"id", "device_code", "name", "protocol", "location", "status", "health_score", "ip_address"});
}

void DevicePage::addDevice() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("新增设备"),
                 {{"device_code", "设备编码", "line"},
                  {"name", "名称", "line"},
                  {"protocol", "协议", "combo", "Modbus TCP", {"Modbus TCP", "Modbus RTU", "OPC UA"}},
                  {"location", "位置", "line"},
                  {"ip_address", "IP 地址", "line"},
                  {"status", "状态", "combo", "offline", {"offline", "online", "warning", "fault"}}},
                 out)) return;
    const ApiResult r = api_->post("/devices", out);
    if (!r.ok) { showError(r); return; }
    refresh();
}

void DevicePage::editDevice() {
    const int id = selectedId(table_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    QJsonObject out;
    if (!runForm(this, QStringLiteral("编辑设备"),
                 {{"name", "名称", "line"},
                  {"protocol", "协议", "line"},
                  {"location", "位置", "line"},
                  {"status", "状态", "line"},
                  {"ip_address", "IP 地址", "line"}},
                 out)) return;
    const ApiResult r = api_->patch(QStringLiteral("/devices/%1").arg(id), out);
    if (!r.ok) { showError(r); return; }
    refresh();
}

void DevicePage::deleteDevice() {
    const int id = selectedId(table_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    if (!confirmDlg(QStringLiteral("删除设备 %1？").arg(id))) return;
    const ApiResult r = api_->del(QStringLiteral("/devices/%1").arg(id));
    if (!r.ok) { showError(r); return; }
    refresh();
}

void DevicePage::testConnection() {
    const int id = selectedId(table_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    const ApiResult r = api_->post(QStringLiteral("/devices/%1/test-connection").arg(id), {});
    if (!r.ok) { showError(r); return; }
    showInfo(r.json.value(QStringLiteral("message")).toString(QStringLiteral("测试完成")));
}

void DevicePage::importDevices() {
    const QString f = pickOpenFile(QStringLiteral("表格 (*.xlsx *.csv)"));
    if (f.isEmpty()) return;
    const ApiResult r = api_->upload("/devices/import", f, "files");
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("导入完成"));
    refresh();
}

void DevicePage::importTags() {
    const QString f = pickOpenFile(QStringLiteral("表格 (*.xlsx *.csv)"));
    if (f.isEmpty()) return;
    const ApiResult r = api_->upload("/devices/tags/import", f, "files");
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("TAG 导入完成"));
    refresh();
}

void DevicePage::downloadTemplate(const QString &path, const QString &name) {
    saveDownload(api_->download(path), name);
}

// ---- Communication ------------------------------------------------------------
CommPage::CommPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("通信管理");
    syncLabel_ = new QLabel(this);
    layout()->addWidget(syncLabel_);
    table_ = makeTable({"ID", "网关编码", "名称", "类型", "地址", "状态"});
    auto *bAdd = btn(QStringLiteral("新增网关"));
    auto *bDel = btn(QStringLiteral("删除网关"));
    auto *bTest = btn(QStringLiteral("测试连通"));
    auto *bImp = btn(QStringLiteral("批量导入"));
    auto *bTpl = btn(QStringLiteral("下载模板"));
    auto *bRef = btn(QStringLiteral("刷新"));
    connect(bAdd, &QPushButton::clicked, this, &CommPage::addGateway);
    connect(bDel, &QPushButton::clicked, this, &CommPage::deleteGateway);
    connect(bTest, &QPushButton::clicked, this, &CommPage::testGateway);
    connect(bImp, &QPushButton::clicked, this, &CommPage::importGateways);
    connect(bTpl, &QPushButton::clicked, this, [this] {
        saveDownload(api_->download("/gateways/import/template"), "gateways_import_template.xlsx"); });
    connect(bRef, &QPushButton::clicked, this, &CommPage::refresh);
    toolbar(this, {bAdd, bDel, bTest, bImp, bTpl, bRef});
}

void CommPage::onEnter() { refresh(); }

void CommPage::refresh() {
    const ApiResult s = api_->get("/communication/sync-status?hours=24");
    if (s.ok) syncLabel_->setText(QStringLiteral("同步状态：%1")
        .arg(QString::fromUtf8(QJsonDocument(s.json).toJson(QJsonDocument::Compact))));
    const ApiResult r = api_->get("/gateways?limit=200");
    if (!r.ok) { showError(r); return; }
    fillTable(table_, jarr(r), {"id", "gateway_code", "name", "type", "address", "status"});
}

void CommPage::addGateway() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("新增网关"),
                 {{"gateway_code", "网关编码", "line"},
                  {"name", "名称", "line"},
                  {"type", "类型", "line"},
                  {"address", "地址", "line"}},
                 out)) return;
    const ApiResult r = api_->post("/gateways", out);
    if (!r.ok) { showError(r); return; }
    refresh();
}

void CommPage::deleteGateway() {
    const int id = selectedId(table_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    if (!confirmDlg(QStringLiteral("删除网关 %1？").arg(id))) return;
    const ApiResult r = api_->del(QStringLiteral("/gateways/%1").arg(id));
    if (!r.ok) { showError(r); return; }
    refresh();
}

void CommPage::testGateway() {
    const int id = selectedId(table_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    QJsonObject body;
    body["gateway_id"] = id;
    const ApiResult r = api_->post("/communication/test", body);
    if (!r.ok) { showError(r); return; }
    showInfo(QString::fromUtf8(QJsonDocument(r.json).toJson(QJsonDocument::Compact)));
}

void CommPage::importGateways() {
    const QString f = pickOpenFile(QStringLiteral("表格 (*.xlsx *.csv)"));
    if (f.isEmpty()) return;
    const ApiResult r = api_->upload("/gateways/import", f, "files");
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("导入完成"));
    refresh();
}


// ---- Alarms -------------------------------------------------------------------
AlarmPage::AlarmPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("报警管理");
    auto *tabs = new QTabWidget(this);
    layout()->addWidget(tabs);
    auto *listPage = new QWidget(this);
    auto *listLayout = new QVBoxLayout(listPage);
    alarmTable_ = new QTableWidget(listPage);
    alarmTable_->setColumnCount(7);
    alarmTable_->setHorizontalHeaderLabels(
        {"ID", "设备", "组分", "级别", "状态", "消息", "触发时间"});
    alarmTable_->horizontalHeader()->setStretchLastSection(true);
    alarmTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    alarmTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    listLayout->addWidget(alarmTable_);
    auto *h = new QHBoxLayout();
    auto *bAck = new QPushButton(QStringLiteral("确认"), listPage);
    auto *bResolve = new QPushButton(QStringLiteral("解决"), listPage);
    auto *bRef = new QPushButton(QStringLiteral("刷新"), listPage);
    h->addWidget(bAck); h->addWidget(bResolve); h->addWidget(bRef); h->addStretch();
    listLayout->addLayout(h);
    connect(bAck, &QPushButton::clicked, this, &AlarmPage::ackAlarm);
    connect(bResolve, &QPushButton::clicked, this, &AlarmPage::resolveAlarm);
    connect(bRef, &QPushButton::clicked, this, &AlarmPage::refreshAlarms);
    tabs->addTab(listPage, QStringLiteral("报警列表"));
    auto *rulePage = new QWidget(this);
    auto *ruleLayout = new QVBoxLayout(rulePage);
    ruleTable_ = new QTableWidget(rulePage);
    ruleTable_->setColumnCount(6);
    ruleTable_->setHorizontalHeaderLabels(
        {"ID", "名称", "设备", "组分", "条件", "启用"});
    ruleTable_->horizontalHeader()->setStretchLastSection(true);
    ruleTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    ruleTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ruleLayout->addWidget(ruleTable_);
    auto *rh = new QHBoxLayout();
    auto *bAddRule = new QPushButton(QStringLiteral("新建规则"), rulePage);
    auto *bDelRule = new QPushButton(QStringLiteral("删除规则"), rulePage);
    auto *bRefRule = new QPushButton(QStringLiteral("刷新规则"), rulePage);
    rh->addWidget(bAddRule); rh->addWidget(bDelRule); rh->addWidget(bRefRule); rh->addStretch();
    ruleLayout->addLayout(rh);
    connect(bAddRule, &QPushButton::clicked, this, &AlarmPage::addRule);
    connect(bDelRule, &QPushButton::clicked, this, &AlarmPage::deleteRule);
    connect(bRefRule, &QPushButton::clicked, this, &AlarmPage::refreshRules);
    tabs->addTab(rulePage, QStringLiteral("报警规则"));
    // 3 s poll: the web page refreshes only manually (no auto-poll value to
    // copy); 3 s is chosen so worst-case visibility (one interval + RTT)
    // stays under the stage 5 criterion "alarm visible within 5 s".
    timer_ = new QTimer(this);
    timer_->setInterval(3000);
    connect(timer_, &QTimer::timeout, this, &AlarmPage::refreshAlarms);
}

void AlarmPage::onEnter() { refreshAlarms(); refreshRules(); timer_->start(); }
void AlarmPage::onLeave() { timer_->stop(); }

void AlarmPage::refreshAlarms() {
    const qint64 t0 = QDateTime::currentMSecsSinceEpoch();
    const ApiResult r = api_->get("/alarms");
    lastPollMs_ = QDateTime::currentMSecsSinceEpoch() - t0;
    if (!r.ok) return;  // poll failures stay silent; manual refresh reports
    fillTable(alarmTable_, jarr(r),
              {"id", "device_id", "component_name", "level", "status", "message", "triggered_at"});
}

void AlarmPage::refreshRules() {
    const ApiResult r = api_->get("/alarms/rules");
    if (!r.ok) { showError(r); return; }
    fillTable(ruleTable_, jarr(r),
              {"id", "name", "device_id", "component_name", "condition", "is_enabled"});
}

void AlarmPage::ackAlarm() {
    const int id = selectedId(alarmTable_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    const ApiResult r = api_->post(QStringLiteral("/alarms/%1/acknowledge").arg(id), {});
    if (!r.ok) { showError(r); return; }
    refreshAlarms();
}

void AlarmPage::resolveAlarm() {
    const int id = selectedId(alarmTable_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    const ApiResult r = api_->post(QStringLiteral("/alarms/%1/resolve").arg(id), {});
    if (!r.ok) { showError(r); return; }
    refreshAlarms();
}

void AlarmPage::addRule() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("新建报警规则"),
                 {{"name", "规则名称", "line"},
                  {"device_id", "设备 ID", "int"},
                  {"component_name", "组分", "line"},
                  {"condition", "条件", "line", "value > 100"},
                  {"level", "级别", "combo", "warning", {"info", "warning", "critical"}},
                  {"is_enabled", "启用", "bool", "true"}},
                 out)) return;
    const ApiResult r = api_->post("/alarms/rules", out);
    if (!r.ok) { showError(r); return; }
    refreshRules();
}

void AlarmPage::deleteRule() {
    const int id = selectedId(ruleTable_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    if (!confirmDlg(QStringLiteral("删除规则 %1？").arg(id))) return;
    const ApiResult r = api_->del(QStringLiteral("/alarms/rules/%1").arg(id));
    if (!r.ok) { showError(r); return; }
    refreshRules();
}

// ---- Data management -----------------------------------------------------------
DataPage::DataPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("数据管理");
    auto *tabs = new QTabWidget(this);
    layout()->addWidget(tabs);
    // Import tab
    auto *imp = new QWidget(this);
    auto *impL = new QVBoxLayout(imp);
    importTable_ = new QTableWidget(imp);
    importTable_->setColumnCount(5);
    importTable_->setHorizontalHeaderLabels({"ID", "文件名", "来源", "行数", "创建时间"});
    importTable_->horizontalHeader()->setStretchLastSection(true);
    importTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    importTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    impL->addWidget(importTable_);
    auto *ih = new QHBoxLayout();
    auto *bImp = new QPushButton(QStringLiteral("导入测量数据"), imp);
    auto *bImpRef = new QPushButton(QStringLiteral("刷新"), imp);
    auto *bTpl = new QPushButton(QStringLiteral("下载模板"), imp);
    ih->addWidget(bImp); ih->addWidget(bImpRef); ih->addWidget(bTpl); ih->addStretch();
    impL->addLayout(ih);
    connect(bImp, &QPushButton::clicked, this, &DataPage::importMeasurements);
    connect(bImpRef, &QPushButton::clicked, this, &DataPage::refreshImports);
    connect(bTpl, &QPushButton::clicked, this, [this] {
        saveDownload(api_->download("/analysis/import/template"), "analysis_import_template.xlsx"); });
    tabs->addTab(imp, QStringLiteral("导入"));
    // Trend tab
    auto *tr = new QWidget(this);
    auto *trL = new QVBoxLayout(tr);
    auto *trH = new QHBoxLayout();
    trendDevice_ = new QComboBox(tr);
    trendComponent_ = new QComboBox(tr);
    trendComponent_->setEditable(true);
    trendHours_ = new QSpinBox(tr);
    trendHours_->setRange(1, 24 * 365);
    trendHours_->setValue(168);
    trendHours_->setSuffix(QStringLiteral(" 小时"));
    auto *bTrend = new QPushButton(QStringLiteral("生成图表"), tr);
    trH->addWidget(new QLabel(QStringLiteral("设备"), tr));
    trH->addWidget(trendDevice_);
    trH->addWidget(new QLabel(QStringLiteral("组分"), tr));
    trH->addWidget(trendComponent_);
    trH->addWidget(trendHours_);
    trH->addWidget(bTrend);
    trH->addStretch();
    trL->addLayout(trH);
    chart_ = new TrendChart(tr);
    chart_->setMinimumHeight(300);
    trL->addWidget(chart_);
    connect(bTrend, &QPushButton::clicked, this, &DataPage::renderTrend);
    connect(trendDevice_, &QComboBox::currentIndexChanged, this, [this] {
        trendComponent_->clear();
        const QString id = trendDevice_->currentData().toString();
        if (id.isEmpty()) return;
        const ApiResult r = api_->get(QStringLiteral("/measurements/components?device_id=%1").arg(id));
        if (r.ok) for (const QJsonValue &v : jarr(r)) trendComponent_->addItem(jstr(v.toObject(), "component_name"));
    });
    tabs->addTab(tr, QStringLiteral("趋势图"));
    // History tab
    auto *hi = new QWidget(this);
    auto *hiL = new QVBoxLayout(hi);
    auto *hiH = new QHBoxLayout();
    histDevice_ = new QComboBox(hi);
    histLimit_ = new QSpinBox(hi);
    histLimit_->setRange(10, 1000);
    histLimit_->setValue(100);
    auto *bHist = new QPushButton(QStringLiteral("查询"), hi);
    auto *bHistCsv = new QPushButton(QStringLiteral("导出本页 CSV"), hi);
    auto *bPrev = new QPushButton(QStringLiteral("上一页"), hi);
    auto *bNext = new QPushButton(QStringLiteral("下一页"), hi);
    hiH->addWidget(new QLabel(QStringLiteral("设备"), hi));
    hiH->addWidget(histDevice_);
    hiH->addWidget(new QLabel(QStringLiteral("每页"), hi));
    hiH->addWidget(histLimit_);
    hiH->addWidget(bHist); hiH->addWidget(bHistCsv); hiH->addWidget(bPrev); hiH->addWidget(bNext);
    hiH->addStretch();
    hiL->addLayout(hiH);
    historyTable_ = new QTableWidget(hi);
    historyTable_->setColumnCount(5);
    historyTable_->setHorizontalHeaderLabels({"ID", "设备", "组分", "值", "时间"});
    historyTable_->horizontalHeader()->setStretchLastSection(true);
    historyTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    historyTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    hiL->addWidget(historyTable_);
    connect(bHist, &QPushButton::clicked, this, [this] { loadHistory(0); });
    connect(bHistCsv, &QPushButton::clicked, this, &DataPage::exportHistoryCsv);
    connect(bPrev, &QPushButton::clicked, this, [this] { loadHistory(histOffset_ - histLimit_->value()); });
    connect(bNext, &QPushButton::clicked, this, [this] { loadHistory(histOffset_ + histLimit_->value()); });
    tabs->addTab(hi, QStringLiteral("历史数据"));
    // Cloud tab
    auto *cl = new QWidget(this);
    auto *clL = new QVBoxLayout(cl);
    cloudTable_ = new QTableWidget(cl);
    cloudTable_->setColumnCount(5);
    cloudTable_->setHorizontalHeaderLabels({"ID", "文件名", "来源", "行数", "创建时间"});
    cloudTable_->horizontalHeader()->setStretchLastSection(true);
    cloudTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    cloudTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    clL->addWidget(cloudTable_);
    auto *bCloud = new QPushButton(QStringLiteral("刷新"), cl);
    clL->addWidget(bCloud);
    connect(bCloud, &QPushButton::clicked, this, &DataPage::refreshCloud);
    tabs->addTab(cl, QStringLiteral("云同步"));
}

void DataPage::onEnter() {
    refreshImports();
    loadDevicesInto(trendDevice_);
    loadDevicesInto(histDevice_);
    refreshCloud();
}

void DataPage::refreshImports() {
    const ApiResult r = api_->get("/measurements/imports?limit=50");
    if (!r.ok) { showError(r); return; }
    fillTable(importTable_, jarr(r), {"id", "filename", "source", "rows_imported", "created_at"});
}

void DataPage::importMeasurements() {
    const QString f = pickOpenFile(QStringLiteral("表格 (*.xlsx *.csv)"));
    if (f.isEmpty()) return;
    const ApiResult r = api_->upload("/measurements/import", f, "files");
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("导入完成"));
    refreshImports();
}

void DataPage::renderTrend() {
    const QString dev = trendDevice_->currentData().toString();
    const QString comp = trendComponent_->currentText();
    if (dev.isEmpty() || comp.isEmpty()) { showInfo(QStringLiteral("请先选设备与组分")); return; }
    const QString q = QStringLiteral("/measurements/trend?device_id=%1&hours=%2&components=%3")
                          .arg(dev, QString::number(trendHours_->value()),
                               QString::fromUtf8(QUrl::toPercentEncoding(comp)));
    const ApiResult r = api_->get(q);
    if (!r.ok) { showError(r); return; }
    QVector<QPointF> pts;
    double x = 0;
    for (const QJsonValue &s : jarr(r)) {
        for (const QJsonValue &p : s.toObject().value("points").toArray()) {
            const QJsonObject o = p.toObject();
            pts.append(QPointF(x++, o.value("value").toDouble()));
        }
    }
    chart_->setPoints(pts, comp);
    showInfo(QStringLiteral("趋势图：%1 个点").arg(pts.size()));
}

void DataPage::loadHistory(int offset) {
    histOffset_ = qMax(0, offset);
    const QString dev = histDevice_->currentData().toString();
    if (dev.isEmpty()) { showInfo(QStringLiteral("请先选设备")); return; }
    const QString q = QStringLiteral("/measurements/history?device_id=%1&limit=%2&offset=%3")
                          .arg(dev, QString::number(histLimit_->value()), QString::number(histOffset_));
    const ApiResult r = api_->get(q);
    if (!r.ok) { showError(r); return; }
    fillTable(historyTable_, jarr(r), {"id", "device_id", "component_name", "value", "time"});
}

void DataPage::exportHistoryCsv() {
    QString csv = QStringLiteral("ID,Device,Component,Value,Time\n");
    for (int i = 0; i < historyTable_->rowCount(); ++i) {
        QStringList cells;
        for (int j = 0; j < historyTable_->columnCount(); ++j)
            cells << (historyTable_->item(i, j) ? historyTable_->item(i, j)->text() : QString());
        csv += cells.join(",") + "\n";
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存 CSV"), QStringLiteral("history.csv"), "CSV (*.csv)");
    if (path.isEmpty()) return;
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(csv.toUtf8());
}

void DataPage::refreshCloud() {
    const ApiResult r = api_->get("/measurements/imports?source=cloud&limit=200");
    if (!r.ok) return;
    fillTable(cloudTable_, jarr(r), {"id", "filename", "source", "rows_imported", "created_at"});
}

// ---- Data analysis -------------------------------------------------------------
AnalysisPage::AnalysisPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("数据分析");
    statusLabel_ = new QLabel(this);
    layout()->addWidget(statusLabel_);
    chart_ = new TrendChart(this);
    chart_->setMinimumHeight(260);
    layout()->addWidget(chart_);
    statsTable_ = makeTable({"列", "均值", "最小值", "最大值", "标准差", "样本数"});
    previewTable_ = makeTable({"行", "数值"});
    auto *bOpen = btn(QStringLiteral("选择文件并导入"));
    auto *bRender = btn(QStringLiteral("生成曲线"));
    auto *bCsv = btn(QStringLiteral("导出 CSV"));
    auto *bPng = btn(QStringLiteral("下载图表"));
    auto *bAi = btn(QStringLiteral("AI 解读"));
    auto *bTpl = btn(QStringLiteral("下载模板"));
    connect(bOpen, &QPushButton::clicked, this, &AnalysisPage::openFile);
    connect(bRender, &QPushButton::clicked, this, &AnalysisPage::renderCurves);
    connect(bCsv, &QPushButton::clicked, this, &AnalysisPage::exportCsv);
    connect(bPng, &QPushButton::clicked, this, &AnalysisPage::downloadPng);
    connect(bAi, &QPushButton::clicked, this, &AnalysisPage::aiRead);
    connect(bTpl, &QPushButton::clicked, this, [this] {
        saveDownload(api_->download("/analysis/import/template"), "analysis_import_template.xlsx"); });
    toolbar(this, {bOpen, bRender, bCsv, bPng, bAi, bTpl});
}

void AnalysisPage::onEnter() {}

void AnalysisPage::openFile() {
    const QString f = pickOpenFile(QStringLiteral("CSV (*.csv);;所有文件 (*)"));
    if (f.isEmpty()) return;
    QFile file(f);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return;
    const QStringList lines = QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts);
    if (lines.isEmpty()) return;
    columns_ = lines[0].split(',');
    series_.clear();
    series_.resize(columns_.size());
    previewTable_->setRowCount(0);
    int rows = 0;
    for (int i = 1; i < lines.size(); ++i) {
        const QStringList cells = lines[i].split(',');
        if (cells.size() < columns_.size()) continue;
        for (int j = 0; j < columns_.size(); ++j) {
            bool ok = false;
            const double v = cells[j].toDouble(&ok);
            if (ok) series_[j].append(v);
        }
        ++rows;
        if (rows <= 50) {
            previewTable_->insertRow(previewTable_->rowCount());
            previewTable_->setItem(previewTable_->rowCount() - 1, 0,
                                   new QTableWidgetItem(QString::number(rows)));
            previewTable_->setItem(previewTable_->rowCount() - 1, 1,
                                   new QTableWidgetItem(cells.join(",")));
        }
    }
    statusLabel_->setText(QStringLiteral("已读入 %1 行，%2 列：%3")
                              .arg(rows).arg(columns_.size()).arg(columns_.join(", ")));
}

void AnalysisPage::renderCurves() {
    if (series_.isEmpty()) { showInfo(QStringLiteral("请先选择文件")); return; }
    // First numeric column with data becomes the curve (web: "Select All Numeric").
    int col = -1;
    for (int i = 0; i < series_.size(); ++i)
        if (!series_[i].isEmpty()) { col = i; break; }
    if (col < 0) { showInfo(QStringLiteral("没有数值列")); return; }
    points_.clear();
    for (int i = 0; i < series_[col].size(); ++i)
        points_.append(QPointF(i, series_[col][i]));
    chart_->setPoints(points_, columns_.value(col));
    statsTable_->setRowCount(0);
    for (int i = 0; i < series_.size(); ++i) {
        if (series_[i].isEmpty()) continue;
        double sum = 0, mn = series_[i][0], mx = series_[i][0];
        for (double v : series_[i]) { sum += v; mn = qMin(mn, v); mx = qMax(mx, v); }
        const double mean = sum / series_[i].size();
        double var = 0;
        for (double v : series_[i]) var += (v - mean) * (v - mean);
        const double sd = qSqrt(var / series_[i].size());
        const int row = statsTable_->rowCount();
        statsTable_->insertRow(row);
        const QStringList vals = {columns_.value(i), QString::number(mean, 'g', 6),
                                  QString::number(mn, 'g', 6), QString::number(mx, 'g', 6),
                                  QString::number(sd, 'g', 6), QString::number(series_[i].size())};
        for (int j = 0; j < vals.size(); ++j)
            statsTable_->setItem(row, j, new QTableWidgetItem(vals[j]));
    }
}

void AnalysisPage::exportCsv() {
    QString csv = QStringLiteral("x,value\n");
    for (const QPointF &p : points_) csv += QStringLiteral("%1,%2\n").arg(p.x()).arg(p.y());
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存 CSV"), QStringLiteral("analysis.csv"), "CSV (*.csv)");
    if (path.isEmpty()) return;
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(csv.toUtf8());
}

void AnalysisPage::downloadPng() {
    const QPixmap pm = chart_->grab();
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存图表"), QStringLiteral("chart.png"), "PNG (*.png)");
    if (path.isEmpty()) return;
    pm.save(path, "PNG");
}

void AnalysisPage::aiRead() {
    if (points_.isEmpty()) { showInfo(QStringLiteral("请先生成曲线")); return; }
    QJsonObject body;
    body["values"] = QJsonArray::fromVariantList(
        [&] { QVariantList l; for (const QPointF &p : points_) l << p.y(); return l; }());
    const ApiResult r = api_->post("/ai/analysis/read", body);
    if (!r.ok) { showError(r); return; }
    showInfo(QString::fromUtf8(QJsonDocument(r.json).toJson(QJsonDocument::Compact)));
}

// ---- AI Center -------------------------------------------------------------------
AiCenterPage::AiCenterPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("AI 中心");
    auto *tabs = new QTabWidget(this);
    layout()->addWidget(tabs);
    deviceBox_ = new QComboBox(this);
    componentEdit_ = new QLineEdit(this);
    componentEdit_->setPlaceholderText(QStringLiteral("组分，如 O2"));
    questionEdit_ = new QLineEdit(this);
    questionEdit_->setPlaceholderText(QStringLiteral("向模型提问…"));
    output_ = new QTextEdit(this);
    output_->setReadOnly(true);
    output_->setMinimumHeight(200);
    auto *top = new QHBoxLayout();
    top->addWidget(new QLabel(QStringLiteral("设备"), this));
    top->addWidget(deviceBox_);
    top->addWidget(new QLabel(QStringLiteral("组分"), this));
    top->addWidget(componentEdit_);
    layout()->addItem(top);
    auto mkTab = [&](const QString &name, const QString &btnText, void (AiCenterPage::*slot)()) {
        auto *w = new QWidget(this);
        auto *l = new QVBoxLayout(w);
        auto *b = new QPushButton(btnText, w);
        l->addWidget(b);
        l->addStretch();
        connect(b, &QPushButton::clicked, this, slot);
        tabs->addTab(w, name);
        return w;
    };
    mkTab(QStringLiteral("诊断"), QStringLiteral("开始诊断"), &AiCenterPage::runDiagnosis);
    mkTab(QStringLiteral("预测"), QStringLiteral("开始预测"), &AiCenterPage::runPrediction);
    mkTab(QStringLiteral("健康评分"), QStringLiteral("评分"), &AiCenterPage::runHealth);
    mkTab(QStringLiteral("选型推荐"), QStringLiteral("推荐"), &AiCenterPage::runSelection);
    // Chat tab (own input row)
    auto *chat = new QWidget(this);
    auto *chatL = new QVBoxLayout(chat);
    auto *chatH = new QHBoxLayout();
    chatH->addWidget(questionEdit_);
    auto *bSend = new QPushButton(QStringLiteral("发送"), chat);
    chatH->addWidget(bSend);
    chatL->addLayout(chatH);
    chatL->addStretch();
    connect(bSend, &QPushButton::clicked, this, &AiCenterPage::sendChat);
    tabs->addTab(chat, QStringLiteral("模型对话"));
    // Models tab
    auto *mdl = new QWidget(this);
    auto *mdlL = new QVBoxLayout(mdl);
    modelTable_ = new QTableWidget(mdl);
    modelTable_->setColumnCount(4);
    modelTable_->setHorizontalHeaderLabels({"ID", "名称", "状态", "大小"});
    modelTable_->horizontalHeader()->setStretchLastSection(true);
    modelTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    modelTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mdlL->addWidget(modelTable_);
    auto *mh = new QHBoxLayout();
    auto *bRefM = new QPushButton(QStringLiteral("刷新状态"), mdl);
    auto *bScan = new QPushButton(QStringLiteral("扫描本地模型"), mdl);
    mh->addWidget(bRefM); mh->addWidget(bScan); mh->addStretch();
    mdlL->addLayout(mh);
    connect(bRefM, &QPushButton::clicked, this, &AiCenterPage::refreshModels);
    connect(bScan, &QPushButton::clicked, this, &AiCenterPage::scanModels);
    tabs->addTab(mdl, QStringLiteral("模型下载"));
    // Engines tab
    auto *eng = new QWidget(this);
    auto *engL = new QVBoxLayout(eng);
    engineTable_ = new QTableWidget(eng);
    engineTable_->setColumnCount(3);
    engineTable_->setHorizontalHeaderLabels({"ID", "名称", "版本"});
    engineTable_->horizontalHeader()->setStretchLastSection(true);
    engineTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    engineTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    engL->addWidget(engineTable_);
    tabs->addTab(eng, QStringLiteral("模型引擎"));
    // Shared output area below the tabs (one widget, one parent).
    layout()->addWidget(new QLabel(QStringLiteral("结果"), this));
    layout()->addWidget(output_);
}

void AiCenterPage::onEnter() {
    loadDevicesInto(deviceBox_);
    refreshModels();
    const ApiResult e = api_->get("/ai/engines");
    if (e.ok) fillTable(engineTable_, jarr(e), {"id", "name", "version"});
}

static QString dumpJson(const QJsonObject &o) {
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented));
}

void AiCenterPage::runDiagnosis() {
    const QString dev = deviceBox_->currentData().toString();
    if (dev.isEmpty()) { showInfo(QStringLiteral("请先选设备")); return; }
    QJsonObject body;
    body["device_id"] = dev.toInt();
    body["component_name"] = componentEdit_->text();
    const ApiResult r = api_->post("/ai/diagnose", body);
    if (!r.ok) { showError(r); return; }
    output_->setPlainText(dumpJson(r.json));
}

void AiCenterPage::runPrediction() {
    const QString dev = deviceBox_->currentData().toString();
    if (dev.isEmpty()) { showInfo(QStringLiteral("请先选设备")); return; }
    QJsonObject body;
    body["device_id"] = dev.toInt();
    body["component_name"] = componentEdit_->text();
    body["horizon_hours"] = 24;
    const ApiResult r = api_->post("/ai/predict", body);
    if (!r.ok) { showError(r); return; }
    output_->setPlainText(dumpJson(r.json));
}

void AiCenterPage::runHealth() {
    const QString dev = deviceBox_->currentData().toString();
    if (dev.isEmpty()) { showInfo(QStringLiteral("请先选设备")); return; }
    const ApiResult r = api_->get(QStringLiteral("/ai/health/%1").arg(dev));
    if (!r.ok) { showError(r); return; }
    output_->setPlainText(dumpJson(r.json));
}

void AiCenterPage::runSelection() {
    QJsonObject body;
    body["device_id"] = deviceBox_->currentData().toString().toInt();
    const ApiResult r = api_->post("/ai/devices/select", body);
    if (!r.ok) { showError(r); return; }
    output_->setPlainText(dumpJson(r.json));
    const ApiResult rec = api_->get("/ai/models/recommend?prefer=small&overseas_first=false&lang=zh");
    if (rec.ok) output_->append(QStringLiteral("\n--- 模型推荐 ---\n") + dumpJson(rec.json));
}

void AiCenterPage::sendChat() {
    const QString q = questionEdit_->text().trimmed();
    if (q.isEmpty()) return;
    QJsonObject body;
    body["message"] = q;
    body["device_id"] = deviceBox_->currentData().toString().toInt();
    const ApiResult r = api_->post("/ai/chat", body);
    if (!r.ok) { showError(r); return; }
    output_->setPlainText(dumpJson(r.json));
}

void AiCenterPage::refreshModels() {
    const ApiResult r = api_->get("/ai/cores");
    if (!r.ok) { showError(r); return; }
    fillTable(modelTable_, jarr(r), {"core_id", "name", "status", "size"});
}

void AiCenterPage::scanModels() {
    const ApiResult r = api_->post("/ai/cores/scan-local", {});
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("扫描完成"));
    refreshModels();
}

// ---- Knowledge ---------------------------------------------------------------------
KnowledgePage::KnowledgePage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("知识库");
    auto *tabs = new QTabWidget(this);
    layout()->addWidget(tabs);
    auto *search = new QWidget(this);
    auto *sL = new QVBoxLayout(search);
    auto *sH = new QHBoxLayout();
    queryEdit_ = new QLineEdit(search);
    queryEdit_->setPlaceholderText(QStringLiteral("搜索知识库…"));
    auto *bSearch = new QPushButton(QStringLiteral("搜索"), search);
    sH->addWidget(queryEdit_); sH->addWidget(bSearch);
    sL->addLayout(sH);
    resultTable_ = new QTableWidget(search);
    resultTable_->setColumnCount(3);
    resultTable_->setHorizontalHeaderLabels({"标题", "来源", "分数"});
    resultTable_->horizontalHeader()->setStretchLastSection(true);
    resultTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    resultTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    sL->addWidget(resultTable_);
    connect(bSearch, &QPushButton::clicked, this, &KnowledgePage::search);
    tabs->addTab(search, QStringLiteral("搜索"));
    auto *up = new QWidget(this);
    auto *uL = new QVBoxLayout(up);
    docTable_ = new QTableWidget(up);
    docTable_->setColumnCount(4);
    docTable_->setHorizontalHeaderLabels({"ID", "标题", "来源", "创建时间"});
    docTable_->horizontalHeader()->setStretchLastSection(true);
    docTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    docTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    uL->addWidget(docTable_);
    auto *uH = new QHBoxLayout();
    auto *bUp = new QPushButton(QStringLiteral("上传文档"), up);
    auto *bTpl = new QPushButton(QStringLiteral("下载导入模板"), up);
    auto *bRef = new QPushButton(QStringLiteral("刷新"), up);
    uH->addWidget(bUp); uH->addWidget(bTpl); uH->addWidget(bRef); uH->addStretch();
    uL->addLayout(uH);
    connect(bUp, &QPushButton::clicked, this, &KnowledgePage::uploadDocs);
    connect(bTpl, &QPushButton::clicked, this, [this] {
        saveDownload(api_->download("/knowledge/documents/import/template"),
                     "knowledge_import_template.xlsx"); });
    connect(bRef, &QPushButton::clicked, this, &KnowledgePage::refreshDocs);
    tabs->addTab(up, QStringLiteral("上传"));
    auto *rag = new QWidget(this);
    auto *rL = new QVBoxLayout(rag);
    auto *rH = new QHBoxLayout();
    ragEdit_ = new QLineEdit(rag);
    ragEdit_->setPlaceholderText(QStringLiteral("向知识库提问…"));
    auto *bAsk = new QPushButton(QStringLiteral("提问"), rag);
    rH->addWidget(ragEdit_); rH->addWidget(bAsk);
    rL->addLayout(rH);
    ragAnswer_ = new QTextEdit(rag);
    ragAnswer_->setReadOnly(true);
    rL->addWidget(ragAnswer_);
    connect(bAsk, &QPushButton::clicked, this, &KnowledgePage::askRag);
    tabs->addTab(rag, QStringLiteral("RAG 对话"));
}

void KnowledgePage::onEnter() { refreshDocs(); }

void KnowledgePage::search() {
    const QString q = queryEdit_->text().trimmed();
    if (q.isEmpty()) return;
    const ApiResult r = api_->get(QStringLiteral("/knowledge/search?q=%1")
                                      .arg(QString::fromUtf8(QUrl::toPercentEncoding(q))));
    if (!r.ok) { showError(r); return; }
    fillTable(resultTable_, jarr(r), {"title", "source", "score"});
}

void KnowledgePage::refreshDocs() {
    const ApiResult r = api_->get("/knowledge/documents?limit=50");
    if (!r.ok) { showError(r); return; }
    fillTable(docTable_, jarr(r), {"id", "title", "source", "created_at"});
}

void KnowledgePage::uploadDocs() {
    const QString f = pickOpenFile(QStringLiteral("文档 (*.csv *.txt *.md *.pdf)"));
    if (f.isEmpty()) return;
    const ApiResult r = api_->upload("/knowledge/documents/import", f, "files");
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("上传完成"));
    refreshDocs();
}

void KnowledgePage::askRag() {
    const QString q = ragEdit_->text().trimmed();
    if (q.isEmpty()) return;
    QJsonObject body;
    body["question"] = q;
    const ApiResult r = api_->post("/ai/knowledge/ask", body);
    if (!r.ok) { showError(r); return; }
    ragAnswer_->setPlainText(dumpJson(r.json));
}

// ---- Templates -----------------------------------------------------------------------
TemplatePage::TemplatePage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("模板下载");
    table_ = makeTable({"ID", "名称", "分类", "版本", "公开", "创建时间"});
    auto *bAdd = btn(QStringLiteral("新建模板"));
    auto *bDup = btn(QStringLiteral("复制"));
    auto *bExp = btn(QStringLiteral("导出"));
    auto *bImp = btn(QStringLiteral("导入"));
    auto *bRef = btn(QStringLiteral("刷新"));
    connect(bAdd, &QPushButton::clicked, this, &TemplatePage::createTemplate);
    connect(bDup, &QPushButton::clicked, this, &TemplatePage::duplicateTemplate);
    connect(bExp, &QPushButton::clicked, this, &TemplatePage::exportTemplate);
    connect(bImp, &QPushButton::clicked, this, &TemplatePage::importTemplate);
    connect(bRef, &QPushButton::clicked, this, &TemplatePage::refresh);
    toolbar(this, {bAdd, bDup, bExp, bImp, bRef});
    logTable_ = makeTable({"ID", "文件名", "状态", "消息", "时间"});
}

void TemplatePage::onEnter() { refresh(); refreshLogs(); }

void TemplatePage::refresh() {
    const ApiResult r = api_->get("/templates");
    if (!r.ok) { showError(r); return; }
    fillTable(table_, jarr(r), {"id", "name", "category", "version", "is_public", "created_at"});
}

void TemplatePage::createTemplate() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("新建模板"),
                 {{"name", "模板名称", "line"},
                  {"category", "分类", "line"},
                  {"description", "描述", "line"},
                  {"content", "内容（JSON）", "text", "{}"}},
                 out)) return;
    const ApiResult r = api_->post("/templates", out);
    if (!r.ok) { showError(r); return; }
    refresh();
}

void TemplatePage::duplicateTemplate() {
    const int id = selectedId(table_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    const ApiResult r = api_->post(QStringLiteral("/templates/%1/duplicate").arg(id), {});
    if (!r.ok) { showError(r); return; }
    refresh();
}

void TemplatePage::exportTemplate() {
    const int id = selectedId(table_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    saveDownload(api_->download(QStringLiteral("/templates/%1/export").arg(id)),
                 QStringLiteral("template_%1.aimstpl").arg(id));
}

void TemplatePage::importTemplate() {
    const QString f = pickOpenFile(QStringLiteral("模板包 (*.aimstpl *.zip)"));
    if (f.isEmpty()) return;
    ApiResult preview = api_->upload("/templates/import?confirm=false", f, "files");
    if (!preview.ok) { showError(preview); return; }
    if (!confirmDlg(QStringLiteral("预览通过，确认导入？"))) return;
    const ApiResult r = api_->upload("/templates/import?confirm=true", f, "files");
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("导入完成"));
    refresh();
    refreshLogs();
}

void TemplatePage::refreshLogs() {
    const ApiResult r = api_->get("/templates/import/logs");
    if (!r.ok) return;
    fillTable(logTable_, jarr(r), {"id", "filename", "status", "message", "created_at"});
}

// ---- Maintenance (incl. Calibration as 6th tab) ---------------------------------------
MaintenancePage::MaintenancePage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("维护管理");
    auto *tabs = new QTabWidget(this);
    layout()->addWidget(tabs);
    // SOP tab
    auto *sop = new QWidget(this);
    auto *sopL = new QVBoxLayout(sop);
    sopOut_ = new QTextEdit(sop); sopOut_->setReadOnly(true);
    auto *bSop = new QPushButton(QStringLiteral("AI 生成 SOP"), sop);
    sopL->addWidget(bSop); sopL->addWidget(sopOut_);
    connect(bSop, &QPushButton::clicked, this, &MaintenancePage::generateSop);
    tabs->addTab(sop, QStringLiteral("SOP"));
    // ROI tab
    auto *roi = new QWidget(this);
    auto *roiL = new QVBoxLayout(roi);
    roiOut_ = new QTextEdit(roi); roiOut_->setReadOnly(true);
    auto *bRoi = new QPushButton(QStringLiteral("AI 计算 ROI"), roi);
    roiL->addWidget(bRoi); roiL->addWidget(roiOut_);
    connect(bRoi, &QPushButton::clicked, this, &MaintenancePage::calcRoi);
    tabs->addTab(roi, QStringLiteral("ROI 计算"));
    // Work orders tab
    auto *wo = new QWidget(this);
    auto *woL = new QVBoxLayout(wo);
    woTable_ = new QTableWidget(wo);
    woTable_->setColumnCount(5);
    woTable_->setHorizontalHeaderLabels({"ID", "标题", "设备", "状态", "创建时间"});
    woTable_->horizontalHeader()->setStretchLastSection(true);
    woTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    woTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    woL->addWidget(woTable_);
    auto *bWo = new QPushButton(QStringLiteral("刷新工单"), wo);
    woL->addWidget(bWo);
    connect(bWo, &QPushButton::clicked, this, &MaintenancePage::refreshWorkOrders);
    tabs->addTab(wo, QStringLiteral("工单"));
    // Import tab
    auto *imp = new QWidget(this);
    auto *impL = new QVBoxLayout(imp);
    auto *bImp = new QPushButton(QStringLiteral("批量导入工单"), imp);
    auto *bTpl = new QPushButton(QStringLiteral("下载导入模板"), imp);
    impL->addWidget(bImp); impL->addWidget(bTpl); impL->addStretch();
    connect(bImp, &QPushButton::clicked, this, [this] {
        const QString f = pickOpenFile(QStringLiteral("表格 (*.xlsx *.csv)"));
        if (f.isEmpty()) return;
        const ApiResult r = api_->upload("/maintenance/work-orders/import", f, "files");
        if (!r.ok) { showError(r); return; }
        showInfo(QStringLiteral("导入完成")); refreshWorkOrders(); });
    connect(bTpl, &QPushButton::clicked, this, [this] {
        saveDownload(api_->download("/maintenance/work-orders/import/template"),
                     "work_orders_import_template.xlsx"); });
    tabs->addTab(imp, QStringLiteral("批量导入"));
    // Maintenance windows tab
    auto *win = new QWidget(this);
    auto *winL = new QVBoxLayout(win);
    windowTable_ = new QTableWidget(win);
    windowTable_->setColumnCount(5);
    windowTable_->setHorizontalHeaderLabels({"ID", "标题", "开始", "结束", "状态"});
    windowTable_->horizontalHeader()->setStretchLastSection(true);
    windowTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    windowTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    winL->addWidget(windowTable_);
    auto *winH = new QHBoxLayout();
    auto *bWin = new QPushButton(QStringLiteral("新建检修窗口"), win);
    auto *bWinRef = new QPushButton(QStringLiteral("刷新"), win);
    winH->addWidget(bWin); winH->addWidget(bWinRef); winH->addStretch();
    winL->addLayout(winH);
    connect(bWin, &QPushButton::clicked, this, &MaintenancePage::createWindow);
    connect(bWinRef, &QPushButton::clicked, this, &MaintenancePage::refreshWindows);
    tabs->addTab(win, QStringLiteral("检修窗口"));
    // Calibration tab (6th tab, per plan §5)
    auto *cal = new QWidget(this);
    auto *calL = new QVBoxLayout(cal);
    calibDevice_ = new QComboBox(cal);
    calibTable_ = new QTableWidget(cal);
    calibTable_->setColumnCount(5);
    calibTable_->setHorizontalHeaderLabels({"ID", "设备", "组分", "标定日期", "结果"});
    calibTable_->horizontalHeader()->setStretchLastSection(true);
    calibTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    calibTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    calL->addWidget(calibTable_);
    auto *calH = new QHBoxLayout();
    auto *bCal = new QPushButton(QStringLiteral("保存标定记录"), cal);
    auto *bDue = new QPushButton(QStringLiteral("即将到期"), cal);
    auto *bCalRef = new QPushButton(QStringLiteral("刷新"), cal);
    calH->addWidget(bCal); calH->addWidget(bDue); calH->addWidget(bCalRef); calH->addStretch();
    calL->addLayout(calH);
    connect(bCal, &QPushButton::clicked, this, &MaintenancePage::submitCalibration);
    connect(bDue, &QPushButton::clicked, this, &MaintenancePage::refreshCalibrationDue);
    connect(bCalRef, &QPushButton::clicked, this, &MaintenancePage::refreshCalibration);
    tabs->addTab(cal, QStringLiteral("标定"));
}

void MaintenancePage::onEnter() {
    refreshWorkOrders();
    refreshWindows();
    refreshCalibration();
    loadDevicesInto(calibDevice_);
}

void MaintenancePage::generateSop() {
    const ApiResult r = api_->post("/ai/sop/generate", {});
    if (!r.ok) { showError(r); return; }
    sopOut_->setPlainText(dumpJson(r.json));
}

void MaintenancePage::calcRoi() {
    const ApiResult r = api_->post("/ai/roi/generate", {});
    if (!r.ok) { showError(r); return; }
    roiOut_->setPlainText(dumpJson(r.json));
}

void MaintenancePage::refreshWorkOrders() {
    const ApiResult r = api_->get("/maintenance/work-orders?limit=100");
    if (!r.ok) { showError(r); return; }
    fillTable(woTable_, jarr(r), {"id", "title", "device_id", "status", "created_at"});
}

void MaintenancePage::refreshWindows() {
    const ApiResult r = api_->get("/maintenance/windows?limit=100&include_ended=true");
    if (!r.ok) { showError(r); return; }
    fillTable(windowTable_, jarr(r), {"id", "title", "start_time", "end_time", "status"});
}

void MaintenancePage::createWindow() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("新建检修窗口"),
                 {{"title", "标题", "line"},
                  {"start_time", "开始时间", "line"},
                  {"end_time", "结束时间", "line"},
                  {"device_id", "设备 ID", "int"}},
                 out)) return;
    const ApiResult r = api_->post("/maintenance/windows", out);
    if (!r.ok) { showError(r); return; }
    refreshWindows();
}

void MaintenancePage::refreshCalibration() {
    const ApiResult r = api_->get("/calibration/");
    if (!r.ok) { showError(r); return; }
    fillTable(calibTable_, jarr(r), {"id", "device_id", "component_name", "calibrated_at", "result"});
}

void MaintenancePage::refreshCalibrationDue() {
    const ApiResult r = api_->get("/calibration/due");
    if (!r.ok) { showError(r); return; }
    fillTable(calibTable_, jarr(r), {"id", "device_id", "component_name", "calibrated_at", "result"});
}

void MaintenancePage::submitCalibration() {
    QJsonObject out;
    const QString dev = calibDevice_->currentData().toString();
    if (!runForm(this, QStringLiteral("保存标定记录"),
                 {{"device_id", "设备 ID", "int", dev},
                  {"component_name", "组分", "line"},
                  {"result", "结果", "line"},
                  {"notes", "备注", "line"}},
                 out)) return;
    const ApiResult r = api_->post("/calibration/", out);
    if (!r.ok) { showError(r); return; }
    refreshCalibration();
}

// ---- Assets -------------------------------------------------------------------------
AssetPage::AssetPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("资产管理");
    table_ = makeTable({"ID", "资产编码", "名称", "类型", "位置", "状态"});
    auto *bAdd = btn(QStringLiteral("新增资产"));
    auto *bDel = btn(QStringLiteral("删除"));
    auto *bImp = btn(QStringLiteral("批量导入"));
    auto *bTpl = btn(QStringLiteral("下载导入模板"));
    auto *bRef = btn(QStringLiteral("刷新"));
    connect(bAdd, &QPushButton::clicked, this, &AssetPage::addAsset);
    connect(bDel, &QPushButton::clicked, this, &AssetPage::deleteAsset);
    connect(bImp, &QPushButton::clicked, this, &AssetPage::importAssets);
    connect(bTpl, &QPushButton::clicked, this, [this] {
        saveDownload(api_->download("/assets/import/template"), "assets_import_template.xlsx"); });
    connect(bRef, &QPushButton::clicked, this, &AssetPage::refresh);
    toolbar(this, {bAdd, bDel, bImp, bTpl, bRef});
}

void AssetPage::onEnter() { refresh(); }

void AssetPage::refresh() {
    const ApiResult r = api_->get("/assets?limit=200");
    if (!r.ok) { showError(r); return; }
    fillTable(table_, jarr(r), {"id", "asset_code", "name", "type", "location", "status"});
}

void AssetPage::addAsset() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("新增资产"),
                 {{"asset_code", "资产编码", "line"},
                  {"name", "名称", "line"},
                  {"type", "类型", "line"},
                  {"location", "位置", "line"},
                  {"status", "状态", "combo", "in_use", {"in_use", "idle", "scrapped"}}},
                 out)) return;
    const ApiResult r = api_->post("/assets", out);
    if (!r.ok) { showError(r); return; }
    refresh();
}

void AssetPage::deleteAsset() {
    const int id = selectedId(table_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    if (!confirmDlg(QStringLiteral("删除资产 %1？").arg(id))) return;
    const ApiResult r = api_->del(QStringLiteral("/assets/%1").arg(id));
    if (!r.ok) { showError(r); return; }
    refresh();
}

void AssetPage::importAssets() {
    const QString f = pickOpenFile(QStringLiteral("表格 (*.xlsx *.csv)"));
    if (f.isEmpty()) return;
    const ApiResult r = api_->upload("/assets/import", f, "files");
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("导入完成"));
    refresh();
}

// ---- Lab ------------------------------------------------------------------------------
LabPage::LabPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("实验室");
    auto *tabs = new QTabWidget(this);
    layout()->addWidget(tabs);
    auto *corr = new QWidget(this);
    auto *corrL = new QVBoxLayout(corr);
    compareOut_ = new QTextEdit(corr); compareOut_->setReadOnly(true);
    auto *bCmp = new QPushButton(QStringLiteral("对比（分析数据）"), corr);
    auto *bCert = new QPushButton(QStringLiteral("AI 认证"), corr);
    corrL->addWidget(bCmp); corrL->addWidget(bCert); corrL->addWidget(compareOut_);
    connect(bCmp, &QPushButton::clicked, this, &LabPage::runCompare);
    connect(bCert, &QPushButton::clicked, this, &LabPage::runCertify);
    tabs->addTab(corr, QStringLiteral("相关性/对比"));
    auto *imp = new QWidget(this);
    auto *impL = new QVBoxLayout(imp);
    sampleTable_ = new QTableWidget(imp);
    sampleTable_->setColumnCount(4);
    sampleTable_->setHorizontalHeaderLabels({"ID", "样品编号", "设备", "采样时间"});
    sampleTable_->horizontalHeader()->setStretchLastSection(true);
    sampleTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    sampleTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    impL->addWidget(sampleTable_);
    auto *impH = new QHBoxLayout();
    auto *bImp = new QPushButton(QStringLiteral("批量导入样品"), imp);
    auto *bTpl = new QPushButton(QStringLiteral("下载导入模板"), imp);
    auto *bRef = new QPushButton(QStringLiteral("刷新"), imp);
    impH->addWidget(bImp); impH->addWidget(bTpl); impH->addWidget(bRef); impH->addStretch();
    impL->addLayout(impH);
    connect(bImp, &QPushButton::clicked, this, &LabPage::importSamples);
    connect(bTpl, &QPushButton::clicked, this, [this] {
        saveDownload(api_->download("/lab/samples/import/template"), "lab_samples_import_template.xlsx"); });
    connect(bRef, &QPushButton::clicked, this, &LabPage::refreshSamples);
    tabs->addTab(imp, QStringLiteral("批量导入"));
    auto *cert = new QWidget(this);
    auto *certL = new QVBoxLayout(cert);
    certTable_ = new QTableWidget(cert);
    certTable_->setColumnCount(4);
    certTable_->setHorizontalHeaderLabels({"ID", "设备", "结果", "时间"});
    certTable_->horizontalHeader()->setStretchLastSection(true);
    certTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    certTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    certL->addWidget(certTable_);
    auto *bCertRef = new QPushButton(QStringLiteral("刷新认证记录"), cert);
    certL->addWidget(bCertRef);
    connect(bCertRef, &QPushButton::clicked, this, &LabPage::refreshCerts);
    tabs->addTab(cert, QStringLiteral("认证记录"));
}

void LabPage::onEnter() { refreshSamples(); refreshCerts(); }

void LabPage::refreshSamples() {
    const ApiResult r = api_->get("/lab/samples?limit=100");
    if (!r.ok) { showError(r); return; }
    fillTable(sampleTable_, jarr(r), {"id", "sample_code", "device_id", "sampled_at"});
}

void LabPage::runCompare() {
    const ApiResult r = api_->post("/lab/analysis-compare", {});
    if (!r.ok) { showError(r); return; }
    compareOut_->setPlainText(dumpJson(r.json));
}

void LabPage::runCertify() {
    const ApiResult r = api_->post("/lab/certify", {});
    if (!r.ok) { showError(r); return; }
    compareOut_->setPlainText(dumpJson(r.json));
    refreshCerts();
}

void LabPage::refreshCerts() {
    const ApiResult r = api_->get("/lab/certifications?latest=true&limit=200");
    if (!r.ok) return;
    fillTable(certTable_, jarr(r), {"id", "device_id", "result", "created_at"});
}

void LabPage::importSamples() {
    const QString f = pickOpenFile(QStringLiteral("表格 (*.xlsx *.csv)"));
    if (f.isEmpty()) return;
    const ApiResult r = api_->upload("/lab/samples/import", f, "files");
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("导入完成"));
    refreshSamples();
}

// ---- Cloud data --------------------------------------------------------------------------
CloudDataPage::CloudDataPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("云数据");
    auto *tabs = new QTabWidget(this);
    layout()->addWidget(tabs);
    auto *src = new QWidget(this);
    auto *srcL = new QVBoxLayout(src);
    srcTable_ = new QTableWidget(src);
    srcTable_->setColumnCount(4);
    srcTable_->setHorizontalHeaderLabels({"ID", "名称", "类型", "地址"});
    srcTable_->horizontalHeader()->setStretchLastSection(true);
    srcTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    srcTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    srcL->addWidget(srcTable_);
    auto *srcH = new QHBoxLayout();
    auto *bSrcAdd = new QPushButton(QStringLiteral("保存数据源"), src);
    auto *bSrcRef = new QPushButton(QStringLiteral("刷新列表"), src);
    srcH->addWidget(bSrcAdd); srcH->addWidget(bSrcRef); srcH->addStretch();
    srcL->addLayout(srcH);
    connect(bSrcAdd, &QPushButton::clicked, this, &CloudDataPage::createSource);
    connect(bSrcRef, &QPushButton::clicked, this, &CloudDataPage::refreshSources);
    tabs->addTab(src, QStringLiteral("数据源"));
    auto *db = new QWidget(this);
    auto *dbL = new QVBoxLayout(db);
    dbTable_ = new QTableWidget(db);
    dbTable_->setColumnCount(4);
    dbTable_->setHorizontalHeaderLabels({"ID", "名称", "类型", "状态"});
    dbTable_->horizontalHeader()->setStretchLastSection(true);
    dbTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    dbTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    dbL->addWidget(dbTable_);
    auto *dbH = new QHBoxLayout();
    auto *bDbAdd = new QPushButton(QStringLiteral("保存数据库"), db);
    auto *bDbRef = new QPushButton(QStringLiteral("刷新数据库"), db);
    auto *bDbList = new QPushButton(QStringLiteral("刷新列表"), db);
    dbH->addWidget(bDbAdd); dbH->addWidget(bDbRef); dbH->addWidget(bDbList); dbH->addStretch();
    dbL->addLayout(dbH);
    connect(bDbAdd, &QPushButton::clicked, this, &CloudDataPage::createDatabase);
    connect(bDbRef, &QPushButton::clicked, this, &CloudDataPage::refreshDatabase);
    connect(bDbList, &QPushButton::clicked, this, &CloudDataPage::refreshDatabases);
    tabs->addTab(db, QStringLiteral("数据库"));
    auto *gap = new QWidget(this);
    auto *gapL = new QVBoxLayout(gap);
    auto *gapH = new QHBoxLayout();
    coverageDevice_ = new QComboBox(gap);
    coverageComponent_ = new QLineEdit(gap);
    coverageComponent_->setPlaceholderText(QStringLiteral("组分，如 O2"));
    coverageHours_ = new QSpinBox(gap);
    coverageHours_->setRange(1, 24 * 365);
    coverageHours_->setValue(168);
    coverageHours_->setSuffix(QStringLiteral(" 小时"));
    coverageInterval_ = new QSpinBox(gap);
    coverageInterval_->setRange(1, 100000);
    coverageInterval_->setValue(60);
    coverageInterval_->setSuffix(QStringLiteral(" 分钟/点"));
    auto *bCov = new QPushButton(QStringLiteral("查询覆盖率 + 化验挂钩"), gap);
    auto *bGap = new QPushButton(QStringLiteral("刷新断点列表"), gap);
    auto *bResolve = new QPushButton(QStringLiteral("标记已处理"), gap);
    gapH->addWidget(new QLabel(QStringLiteral("设备"), gap));
    gapH->addWidget(coverageDevice_);
    gapH->addWidget(coverageComponent_);
    gapH->addWidget(coverageHours_);
    gapH->addWidget(coverageInterval_);
    gapH->addWidget(bCov); gapH->addWidget(bGap); gapH->addWidget(bResolve); gapH->addStretch();
    gapL->addLayout(gapH);
    coverageLabel_ = new QLabel(gap);
    gapL->addWidget(coverageLabel_);
    gapTable_ = new QTableWidget(gap);
    gapTable_->setColumnCount(7);
    gapTable_->setHorizontalHeaderLabels({"ID", "设备", "组分", "开始", "结束", "断点分钟", "严重度"});
    gapTable_->horizontalHeader()->setStretchLastSection(true);
    gapTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    gapTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    gapL->addWidget(gapTable_);
    connect(bCov, &QPushButton::clicked, this, &CloudDataPage::loadCoverage);
    connect(bGap, &QPushButton::clicked, this, &CloudDataPage::refreshGaps);
    connect(bResolve, &QPushButton::clicked, this, [this] {
        const int id = selectedId(gapTable_);
        if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
        const ApiResult r = api_->post(QStringLiteral("/external/gaps/%1/resolve").arg(id), {});
        if (!r.ok) { showError(r); return; }
        refreshGaps(); });
    tabs->addTab(gap, QStringLiteral("数据连续性"));
}

void CloudDataPage::onEnter() {
    refreshSources();
    refreshDatabases();
    refreshGaps();
    loadDevicesInto(coverageDevice_);
}

void CloudDataPage::refreshSources() {
    const ApiResult r = api_->get("/external/sources?limit=100");
    if (!r.ok) { showError(r); return; }
    fillTable(srcTable_, jarr(r), {"id", "name", "type", "url"});
}

void CloudDataPage::createSource() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("保存数据源"),
                 {{"name", "名称", "line"},
                  {"type", "类型", "line"},
                  {"url", "地址", "line"},
                  {"username", "用户名", "line"},
                  {"password", "密码", "password"}},
                 out)) return;
    const ApiResult r = api_->post("/external/sources", out);
    if (!r.ok) { showError(r); return; }
    refreshSources();
}

void CloudDataPage::refreshDatabases() {
    const ApiResult r = api_->get("/external/databases?limit=200");
    if (!r.ok) { showError(r); return; }
    fillTable(dbTable_, jarr(r), {"id", "name", "type", "status"});
}

void CloudDataPage::createDatabase() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("保存数据库"),
                 {{"name", "名称", "line"},
                  {"type", "类型", "line"},
                  {"source_id", "数据源 ID", "int"}},
                 out)) return;
    const ApiResult r = api_->post("/external/databases", out);
    if (!r.ok) { showError(r); return; }
    refreshDatabases();
}

void CloudDataPage::refreshDatabase() {
    const int id = selectedId(dbTable_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    const ApiResult r = api_->post(QStringLiteral("/external/databases/%1/refresh").arg(id), {});
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("刷新已触发"));
    refreshDatabases();
}

void CloudDataPage::refreshGaps() {
    // Web: GET /external/gaps?limit=200 (no trailing slash — the slash 404s).
    const ApiResult r = api_->get("/external/gaps?limit=200");
    if (!r.ok) { showError(r); return; }
    fillTable(gapTable_, jarr(r), {"id", "device_id", "component_name", "gap_start", "gap_end", "gap_minutes", "severity"});
}

void CloudDataPage::loadCoverage() {
    // Web: coverage needs device_id + component_name (+ hours=168,
    // expected_interval_minutes=60 defaults), plus /lab/data-coverage.
    const QString dev = coverageDevice_->currentData().toString();
    const QString comp = coverageComponent_->text().trimmed();
    if (dev.isEmpty() || comp.isEmpty()) { showInfo(QStringLiteral("请选择设备并填写组分名")); return; }
    const QString q = QStringLiteral("/external/coverage?device_id=%1&component_name=%2&hours=%3&expected_interval_minutes=%4")
                          .arg(dev, QString::fromUtf8(QUrl::toPercentEncoding(comp)),
                               QString::number(coverageHours_->value()),
                               QString::number(coverageInterval_->value()));
    const ApiResult r = api_->get(q);
    if (!r.ok) { showError(r); return; }
    const ApiResult lab = api_->get(QStringLiteral("/lab/data-coverage?device_id=%1&component_name=%2")
                                        .arg(dev, QString::fromUtf8(QUrl::toPercentEncoding(comp))));
    coverageLabel_->setText(dumpJson(r.json) + (lab.ok ? QStringLiteral("\n--- 化验挂钩 ---\n") + dumpJson(lab.json) : QString()));
}

// ---- System ----------------------------------------------------------------------------------
SystemPage::SystemPage(ApiClient *api, QWidget *parent) : PageBase(api, parent) {
    title_ = QStringLiteral("系统设置");
    auto *tabs = new QTabWidget(this);
    layout()->addWidget(tabs);
    // Login tab: session info + logout
    auto *login = new QWidget(this);
    auto *loginL = new QVBoxLayout(login);
    loginL->addWidget(new QLabel(QStringLiteral("当前用户：%1").arg(api_->currentUser()), login));
    loginL->addWidget(new QLabel(QStringLiteral("后端：%1").arg(api_->baseUrl()), login));
    auto *bLogout = new QPushButton(QStringLiteral("退出登录"), login);
    loginL->addWidget(bLogout);
    loginL->addStretch();
    connect(bLogout, &QPushButton::clicked, this, &SystemPage::logout);
    tabs->addTab(login, QStringLiteral("登录"));
    // Users tab
    auto *users = new QWidget(this);
    auto *uL = new QVBoxLayout(users);
    userTable_ = new QTableWidget(users);
    userTable_->setColumnCount(4);
    userTable_->setHorizontalHeaderLabels({"ID", "用户名", "邮箱", "超管"});
    userTable_->horizontalHeader()->setStretchLastSection(true);
    userTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    userTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    uL->addWidget(userTable_);
    auto *uH = new QHBoxLayout();
    auto *bUAdd = new QPushButton(QStringLiteral("新增用户"), users);
    auto *bUDel = new QPushButton(QStringLiteral("删除用户"), users);
    auto *bURef = new QPushButton(QStringLiteral("刷新"), users);
    uH->addWidget(bUAdd); uH->addWidget(bUDel); uH->addWidget(bURef); uH->addStretch();
    uL->addLayout(uH);
    connect(bUAdd, &QPushButton::clicked, this, &SystemPage::addUser);
    connect(bUDel, &QPushButton::clicked, this, &SystemPage::deleteUser);
    connect(bURef, &QPushButton::clicked, this, &SystemPage::refreshUsers);
    tabs->addTab(users, QStringLiteral("用户"));
    // Roles tab
    auto *roles = new QWidget(this);
    auto *rL = new QVBoxLayout(roles);
    roleTable_ = new QTableWidget(roles);
    roleTable_->setColumnCount(3);
    roleTable_->setHorizontalHeaderLabels({"ID", "角色", "描述"});
    roleTable_->horizontalHeader()->setStretchLastSection(true);
    roleTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    roleTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rL->addWidget(roleTable_);
    auto *bRRef = new QPushButton(QStringLiteral("刷新"), roles);
    rL->addWidget(bRRef);
    connect(bRRef, &QPushButton::clicked, this, &SystemPage::refreshRoles);
    tabs->addTab(roles, QStringLiteral("角色"));
    // Settings tab
    auto *settings = new QWidget(this);
    auto *sL = new QVBoxLayout(settings);
    settingsEdit_ = new QTextEdit(settings);
    sL->addWidget(settingsEdit_);
    auto *bSave = new QPushButton(QStringLiteral("保存设置"), settings);
    sL->addWidget(bSave);
    connect(bSave, &QPushButton::clicked, this, &SystemPage::saveSettings);
    tabs->addTab(settings, QStringLiteral("设置"));
    // Audit tab
    auto *audit = new QWidget(this);
    auto *aL = new QVBoxLayout(audit);
    auditTable_ = new QTableWidget(audit);
    auditTable_->setColumnCount(4);
    auditTable_->setHorizontalHeaderLabels({"ID", "用户", "操作", "时间"});
    auditTable_->horizontalHeader()->setStretchLastSection(true);
    auditTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    auditTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    aL->addWidget(auditTable_);
    auto *aH = new QHBoxLayout();
    auto *bARef = new QPushButton(QStringLiteral("刷新"), audit);
    auto *bAExp = new QPushButton(QStringLiteral("导出"), audit);
    aH->addWidget(bARef); aH->addWidget(bAExp); aH->addStretch();
    aL->addLayout(aH);
    connect(bARef, &QPushButton::clicked, this, &SystemPage::refreshAudit);
    connect(bAExp, &QPushButton::clicked, this, &SystemPage::exportAudit);
    tabs->addTab(audit, QStringLiteral("审计日志"));
    // Components tab
    auto *comp = new QWidget(this);
    auto *cL = new QVBoxLayout(comp);
    compTable_ = new QTableWidget(comp);
    compTable_->setColumnCount(3);
    compTable_->setHorizontalHeaderLabels({"名称", "版本", "状态"});
    compTable_->horizontalHeader()->setStretchLastSection(true);
    compTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    compTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    cL->addWidget(compTable_);
    auto *bCRef = new QPushButton(QStringLiteral("刷新"), comp);
    cL->addWidget(bCRef);
    connect(bCRef, &QPushButton::clicked, this, &SystemPage::refreshComponents);
    tabs->addTab(comp, QStringLiteral("组件"));
    // Advanced tab
    auto *adv = new QWidget(this);
    auto *advL = new QVBoxLayout(adv);
    auto *bAdvExp = new QPushButton(QStringLiteral("导出高级配置"), adv);
    auto *bAdvReset = new QPushButton(QStringLiteral("重置高级配置"), adv);
    advL->addWidget(bAdvExp); advL->addWidget(bAdvReset); advL->addStretch();
    connect(bAdvExp, &QPushButton::clicked, this, &SystemPage::exportAdvanced);
    connect(bAdvReset, &QPushButton::clicked, this, &SystemPage::resetAdvanced);
    tabs->addTab(adv, QStringLiteral("高级"));
    // Network tab
    auto *net = new QWidget(this);
    auto *netL = new QVBoxLayout(net);
    networkOut_ = new QTextEdit(net); networkOut_->setReadOnly(true);
    auto *bNet = new QPushButton(QStringLiteral("刷新网络配置"), net);
    auto *bNetTest = new QPushButton(QStringLiteral("网络测试"), net);
    netL->addWidget(bNet); netL->addWidget(bNetTest); netL->addWidget(networkOut_);
    connect(bNet, &QPushButton::clicked, this, &SystemPage::refreshNetwork);
    connect(bNetTest, &QPushButton::clicked, this, &SystemPage::testNetwork);
    tabs->addTab(net, QStringLiteral("网络"));
    // Security tab
    auto *sec = new QWidget(this);
    auto *secL = new QVBoxLayout(sec);
    securityOut_ = new QTextEdit(sec); securityOut_->setReadOnly(true);
    auto *bSec = new QPushButton(QStringLiteral("运行安全检查"), sec);
    secL->addWidget(bSec); secL->addWidget(securityOut_);
    connect(bSec, &QPushButton::clicked, this, &SystemPage::runSecurityCheck);
    tabs->addTab(sec, QStringLiteral("安全检查"));
    // Password tab
    auto *pw = new QWidget(this);
    auto *pwL = new QFormLayout(pw);
    curPw_ = new QLineEdit(pw); curPw_->setEchoMode(QLineEdit::Password);
    newPw_ = new QLineEdit(pw); newPw_->setEchoMode(QLineEdit::Password);
    newPw2_ = new QLineEdit(pw); newPw2_->setEchoMode(QLineEdit::Password);
    pwL->addRow(QStringLiteral("当前密码"), curPw_);
    pwL->addRow(QStringLiteral("新密码"), newPw_);
    pwL->addRow(QStringLiteral("确认新密码"), newPw2_);
    auto *bPw = new QPushButton(QStringLiteral("修改密码"), pw);
    pwL->addWidget(bPw);
    connect(bPw, &QPushButton::clicked, this, &SystemPage::changePassword);
    tabs->addTab(pw, QStringLiteral("修改密码"));
    // Self-test tab (web "Function Test")
    auto *self = new QWidget(this);
    auto *selfL = new QVBoxLayout(self);
    selfL->addWidget(new QLabel(QStringLiteral("功能自测：依次调用 /health 与 /auth/me，检查后端连通与会话。"), self));
    auto *bSelf = new QPushButton(QStringLiteral("运行自测"), self);
    selfL->addWidget(bSelf);
    selfL->addStretch();
    connect(bSelf, &QPushButton::clicked, this, [this] {
        const ApiResult h = api_->get("/health");
        const ApiResult m = api_->me();
        showInfo(h.ok && m.ok ? QStringLiteral("自测通过：后端连通，会话有效。")
                              : QStringLiteral("自测失败：%1").arg(h.ok ? m.error : h.error));
    });
    tabs->addTab(self, QStringLiteral("功能自测"));
}

void SystemPage::onEnter() {
    refreshUsers();
    refreshRoles();
    refreshSettings();
    refreshAudit();
    refreshComponents();
}

void SystemPage::refreshUsers() {
    const ApiResult r = api_->get("/system/users?limit=200");
    if (!r.ok) { showError(r); return; }
    fillTable(userTable_, jarr(r), {"id", "username", "email", "is_superuser"});
}

void SystemPage::addUser() {
    QJsonObject out;
    if (!runForm(this, QStringLiteral("新增用户"),
                 {{"username", "用户名", "line"},
                  {"email", "邮箱", "line"},
                  {"password", "密码", "password"},
                  {"is_superuser", "超管", "bool", "false"}},
                 out)) return;
    const ApiResult r = api_->post("/system/users", out);
    if (!r.ok) { showError(r); return; }
    refreshUsers();
}

void SystemPage::deleteUser() {
    const int id = selectedId(userTable_);
    if (id < 0) { showInfo(QStringLiteral("请先选一行")); return; }
    if (!confirmDlg(QStringLiteral("删除用户 %1？").arg(id))) return;
    const ApiResult r = api_->del(QStringLiteral("/system/users/%1").arg(id));
    if (!r.ok) { showError(r); return; }
    refreshUsers();
}

void SystemPage::refreshRoles() {
    const ApiResult r = api_->get("/system/roles");
    if (!r.ok) return;
    fillTable(roleTable_, jarr(r), {"id", "name", "description"});
}

void SystemPage::refreshSettings() {
    const ApiResult r = api_->get("/system/settings");
    if (!r.ok) return;
    settingsEdit_->setPlainText(dumpJson(r.json));
}

void SystemPage::saveSettings() {
    const QJsonDocument doc = QJsonDocument::fromJson(settingsEdit_->toPlainText().toUtf8());
    if (!doc.isObject()) { showInfo(QStringLiteral("设置不是合法 JSON")); return; }
    const ApiResult r = api_->put("/system/settings", doc.object());
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("设置已保存"));
}

void SystemPage::refreshAudit() {
    const ApiResult r = api_->get("/system/audit-logs?limit=100");
    if (!r.ok) return;
    fillTable(auditTable_, jarr(r), {"id", "username", "action", "created_at"});
}

void SystemPage::exportAudit() {
    saveDownload(api_->download("/system/audit/export?format=csv"), "audit_logs.csv");
}

void SystemPage::refreshComponents() {
    const ApiResult r = api_->get("/system/components");
    if (!r.ok) return;
    fillTable(compTable_, jarr(r), {"name", "version", "status"});
}

void SystemPage::runSecurityCheck() {
    // Web: POST /system/security-check with '{}' (GET is 405).
    const ApiResult r = api_->post("/system/security-check", {});
    if (!r.ok) { showError(r); return; }
    securityOut_->setPlainText(dumpJson(r.json));
}

void SystemPage::refreshNetwork() {
    const ApiResult r = api_->get("/system/network");
    if (!r.ok) { showError(r); return; }
    networkOut_->setPlainText(dumpJson(r.json));
}

void SystemPage::testNetwork() {
    const ApiResult r = api_->post("/system/network/test", {});
    if (!r.ok) { showError(r); return; }
    networkOut_->setPlainText(dumpJson(r.json));
}

void SystemPage::exportAdvanced() {
    saveDownload(api_->download("/system/advanced/export"), "advanced_config.json");
}

void SystemPage::resetAdvanced() {
    if (!confirmDlg(QStringLiteral("重置高级配置？该操作不可撤销。"))) return;
    const ApiResult r = api_->post("/system/advanced/reset", {});
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("已重置"));
}

void SystemPage::changePassword() {
    if (newPw_->text() != newPw2_->text()) {
        showInfo(QStringLiteral("两次新密码不一致"));
        return;
    }
    const ApiResult r = api_->changePassword(curPw_->text(), newPw_->text());
    if (!r.ok) { showError(r); return; }
    showInfo(QStringLiteral("密码已修改"));
}

void SystemPage::logout() {
    api_->logout();
    emit requestLogout();
}

}  // namespace aims
