// AIMS Qt frontend — the 14 pages.
// Each page mirrors one web page under frontend_src/html/pages/*.html,
// calling the same /api/v1/* endpoints the web JS calls (see the per-file
// endpoint map in the stage 5 report §3). Pages load on entry (showPage
// parity) and refresh on demand; the alarm list additionally polls every
// 5 s (the web page only refreshes manually — the 5 s poll is new, added
// to meet the stage 5 acceptance criterion "alarm visible within 5 s").
#pragma once
#include <QChartView>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTextEdit>
#include <QTimer>
#include <QWidget>

#include "api_client.h"
#include "trend_chart.h"

namespace aims {

// ---- shared helpers -------------------------------------------------------
QString jstr(const QJsonObject &o, const char *key, const QString &fallback = {});
QString jnum(const QJsonObject &o, const char *key);  // numbers without trailing .0
bool jbool(const QJsonObject &o, const char *key);
QJsonArray jarr(const ApiResult &r);  // top-level array, or "items"/"data" member

// Small modal form: fields are {key,label,kind,options,default}.
// kind: "line" | "int" | "double" | "combo" | "bool" | "password" | "text".
struct FormField {
    QString key, label, kind = "line", value;
    QStringList options;
};
bool runForm(QWidget *parent, const QString &title,
             const QList<FormField> &fields, QJsonObject &out);

// Base class: holds the ApiClient, a vertical layout, table helpers.
class PageBase : public QWidget {
    Q_OBJECT
public:
    explicit PageBase(ApiClient *api, QWidget *parent = nullptr);
    virtual void onEnter() {}   // called when the page becomes visible
    virtual void onLeave() {}
    QString pageTitle() const { return title_; }

protected:
    ApiClient *api_;
    QString title_;
    QTableWidget *makeTable(const QStringList &headers);
    void fillTable(QTableWidget *t, const QJsonArray &rows,
                   const QStringList &keys);
    void showError(const ApiResult &r);
    void showInfo(const QString &msg);
    bool confirmDlg(const QString &msg);
    QString pickOpenFile(const QString &filter);
    bool saveDownload(const ApiResult &r, const QString &suggestedName);
    QPushButton *btn(const QString &text, const char *slot = nullptr);
    void loadDevicesInto(QComboBox *box);  // value = device id, text = name
};

class DashboardPage : public PageBase {
    Q_OBJECT
public:
    explicit DashboardPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
    void onLeave() override;
private slots:
    void refresh();
    void exportCsv();
private:
    QLabel *kpiTotal_, *kpiOnline_, *kpiFault_, *kpiAlarms_, *kpiWo_;
    QTableWidget *table_;
    QChartView *pieView_ = nullptr;
    QTimer *timer_ = nullptr;
};

class DevicePage : public PageBase {
    Q_OBJECT
public:
    explicit DevicePage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void refresh();
    void addDevice();
    void editDevice();
    void deleteDevice();
    void testConnection();
    void importDevices();
    void importTags();
    void downloadTemplate(const QString &path, const QString &name);
private:
    QTableWidget *table_;
    QLineEdit *filter_;
};

class CommPage : public PageBase {
    Q_OBJECT
public:
    explicit CommPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void refresh();
    void addGateway();
    void deleteGateway();
    void testGateway();
    void importGateways();
private:
    QTableWidget *table_;
    QLabel *syncLabel_;
};

class AlarmPage : public PageBase {
    Q_OBJECT
public:
    explicit AlarmPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
    void onLeave() override;
    // Test hook: last poll latency (ms) from request start to table filled.
    qint64 lastPollMs() const { return lastPollMs_; }
    int pollIntervalMs() const { return 3000; }
private slots:
    void refreshAlarms();
    void refreshRules();
    void ackAlarm();
    void resolveAlarm();
    void addRule();
    void deleteRule();
private:
    QTableWidget *alarmTable_, *ruleTable_;
    QTimer *timer_ = nullptr;
    qint64 lastPollMs_ = -1;
};

class DataPage : public PageBase {
    Q_OBJECT
public:
    explicit DataPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void refreshImports();
    void importMeasurements();
    void renderTrend();
    void loadHistory(int offset);
    void exportHistoryCsv();
    void refreshCloud();
private:
    QTableWidget *importTable_, *historyTable_, *cloudTable_;
    TrendChart *chart_;
    QComboBox *trendDevice_, *trendComponent_;
    QSpinBox *trendHours_;
    QComboBox *histDevice_;
    QSpinBox *histLimit_;
    int histOffset_ = 0;
};

class AnalysisPage : public PageBase {
    Q_OBJECT
public:
    explicit AnalysisPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void openFile();
    void renderCurves();
    void exportCsv();
    void downloadPng();
    void aiRead();
private:
    TrendChart *chart_;
    QTableWidget *statsTable_, *previewTable_;
    QVector<QPointF> points_;
    QStringList columns_;
    QVector<QVector<double>> series_;  // per selected numeric column
    QLabel *statusLabel_;
};

class AiCenterPage : public PageBase {
    Q_OBJECT
public:
    explicit AiCenterPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void runDiagnosis();
    void runPrediction();
    void runHealth();
    void runSelection();
    void sendChat();
    void refreshModels();
    void scanModels();
private:
    QComboBox *deviceBox_;
    QLineEdit *componentEdit_, *questionEdit_;
    QTextEdit *output_;
    QTableWidget *modelTable_, *engineTable_;
};

class KnowledgePage : public PageBase {
    Q_OBJECT
public:
    explicit KnowledgePage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void search();
    void refreshDocs();
    void uploadDocs();
    void askRag();
private:
    QTableWidget *docTable_, *resultTable_;
    QLineEdit *queryEdit_, *ragEdit_;
    QTextEdit *ragAnswer_;
};

class TemplatePage : public PageBase {
    Q_OBJECT
public:
    explicit TemplatePage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void refresh();
    void createTemplate();
    void duplicateTemplate();
    void exportTemplate();
    void importTemplate();
    void refreshLogs();
private:
    QTableWidget *table_, *logTable_;
};

class MaintenancePage : public PageBase {
    Q_OBJECT
public:
    explicit MaintenancePage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void generateSop();
    void calcRoi();
    void refreshWorkOrders();
    void refreshWindows();
    void createWindow();
    void refreshCalibration();
    void refreshCalibrationDue();
    void submitCalibration();
private:
    QTableWidget *woTable_, *windowTable_, *calibTable_;
    QTextEdit *sopOut_, *roiOut_;
    QComboBox *calibDevice_;
};

class AssetPage : public PageBase {
    Q_OBJECT
public:
    explicit AssetPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void refresh();
    void addAsset();
    void deleteAsset();
    void importAssets();
private:
    QTableWidget *table_;
};

class LabPage : public PageBase {
    Q_OBJECT
public:
    explicit LabPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void refreshSamples();
    void runCompare();
    void runCertify();
    void refreshCerts();
    void importSamples();
private:
    QTableWidget *sampleTable_, *certTable_;
    QTextEdit *compareOut_;
};

class CloudDataPage : public PageBase {
    Q_OBJECT
public:
    explicit CloudDataPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
private slots:
    void refreshSources();
    void createSource();
    void refreshDatabases();
    void createDatabase();
    void refreshDatabase();
    void refreshGaps();
    void loadCoverage();
private:
    QTableWidget *srcTable_, *dbTable_, *gapTable_;
    QComboBox *coverageDevice_;
    QLineEdit *coverageComponent_;
    QSpinBox *coverageHours_, *coverageInterval_;
    QLabel *coverageLabel_;
};

class SystemPage : public PageBase {
    Q_OBJECT
public:
    explicit SystemPage(ApiClient *api, QWidget *parent = nullptr);
    void onEnter() override;
signals:
    void requestLogout();
    void requestRelogin();
private slots:
    void refreshUsers();
    void addUser();
    void deleteUser();
    void refreshRoles();
    void refreshSettings();
    void saveSettings();
    void refreshAudit();
    void exportAudit();
    void refreshComponents();
    void runSecurityCheck();
    void refreshNetwork();
    void testNetwork();
    void exportAdvanced();
    void resetAdvanced();
    void changePassword();
    void logout();
private:
    QTableWidget *userTable_, *roleTable_, *auditTable_, *compTable_;
    QTextEdit *settingsEdit_, *securityOut_, *networkOut_;
    QLineEdit *curPw_, *newPw_, *newPw2_;
};

}  // namespace aims
