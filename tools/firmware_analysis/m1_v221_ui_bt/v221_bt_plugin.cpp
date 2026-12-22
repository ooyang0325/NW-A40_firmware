#include <QQmlExtensionPlugin>
#include <QTimer>
#include <QVariantList>
#include <QStringList>
#include <QtQml/qqml.h>
#include <dlfcn.h>
#include <string>
#include <vector>

class V221Bt : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList rows READ rows NOTIFY rowsChanged)
public:
    explicit V221Bt(QObject *parent = nullptr) : QObject(parent) {
        library_ = dlopen("libBtTransmitterService.so", RTLD_NOW | RTLD_LOCAL);
        if (library_) {
            auto factory = reinterpret_cast<void *(*)()>(dlsym(library_,
                "_ZN3pst8services33BtTransmitterServiceClientFactory14CreateInstanceEv"));
            if (factory) service_ = factory();
            if (service_) {
                auto connect = reinterpret_cast<void (*)(void *)>(dlsym(library_,
                    "_ZN3pst8services6binder17ServiceClientBase7ConnectEv"));
                if (connect) connect(static_cast<char *>(service_) + 4);
            }
        }
        auto timer = new QTimer(this);
        timer->setInterval(1000);
        QObject::connect(timer, &QTimer::timeout, this, &V221Bt::refresh);
        timer->start();
        refresh();
    }
    ~V221Bt() override { if (library_) dlclose(library_); }
    QVariantList rows() const { return rows_; }
signals:
    void rowsChanged();
private:
    void refresh() {
        QVariantList next;
        if (service_) {
            auto vtable = *static_cast<void **>(service_);
            auto slot = [vtable](unsigned offset) {
                return static_cast<void **>(vtable)[offset / sizeof(void *)];
            };
            auto status = reinterpret_cast<int (*)(void *)>(slot(0x0c));
            int connected = status ? status(service_) : 0;
            if (connected) {
                next << QVariantList{QStringLiteral("Connection"), QStringLiteral("Connected")};
                std::vector<unsigned char> address;
                std::string name;
                auto info = reinterpret_cast<bool (*)(void *, std::vector<unsigned char> *,
                                                        std::string *)>(slot(0x14));
                if (info && info(service_, &address, &name)) {
                    if (!name.empty())
                        next << QVariantList{QStringLiteral("Connected device"), QString::fromUtf8(name.c_str())};
                    if (!address.empty()) {
                        QStringList parts;
                        for (unsigned char byte : address)
                            parts << QString::number(byte, 16).rightJustified(2, QLatin1Char('0')).toUpper();
                        next << QVariantList{QStringLiteral("Peer address"), parts.join(QLatin1Char(':'))};
                    }
                }
                int codec = 0, frequency = 0, channel = 0;
                bool scms = false;
                auto sound = reinterpret_cast<void (*)(void *, int *, int *, int *, bool *)>(slot(0x68));
                if (sound) {
                    sound(service_, &codec, &frequency, &channel, &scms);
                    const char *codecName = codec == 1 ? "LDAC" : codec == 2 ? "aptX" :
                                            codec == 4 ? "aptX HD" : codec == 8 ? "SBC" : "Unknown";
                    next << QVariantList{QStringLiteral("Codec"), QString::fromLatin1(codecName)};
                    if (frequency)
                        next << QVariantList{QStringLiteral("Sample rate code"), QString::number(frequency)};
                }
            } else {
                next << QVariantList{QStringLiteral("Connection"), QStringLiteral("Not connected")};
            }
        } else {
            next << QVariantList{QStringLiteral("Connection"), QStringLiteral("Unavailable")};
        }
        if (next != rows_) { rows_ = next; emit rowsChanged(); }
    }
    void *library_ = nullptr;
    void *service_ = nullptr;
    QVariantList rows_;
};

class V221Plugin : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.qt-project.Qt.QQmlExtensionInterface")
public:
    void registerTypes(const char *uri) override {
        qmlRegisterType<V221Bt>(uri, 1, 0, "V221Bt");
    }
};

#include "v221_bt_plugin.moc"
