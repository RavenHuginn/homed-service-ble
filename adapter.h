#ifndef ADAPTER_H
#define ADAPTER_H

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusPendingCallWatcher>
#include <QMap>
#include <QQueue>
#include <QSettings>
#include <QTimer>

typedef QMap <QString, QVariant> PropertyList;
typedef QMap <QString, PropertyList> InterfaceList;
typedef QMap <QDBusObjectPath, InterfaceList> ManagedObjectList;

class Adapter : public QObject
{
    Q_OBJECT

public:

    Adapter(QSettings *config, QObject *parent);
    void pollDevice(const QString &address);

private:

    QDBusConnection m_bus;
    QString m_path;
    bool m_debug;

    QTimer *m_pollTimer;
    QTimer *m_watchdogTimer;
    QQueue <QString> m_pollQueue;
    QString m_currentPoll;
    quint32 m_pollSeq;
    qint64 m_lastActivity;
    QMap <QString, QString> m_names;

    QString devicePath(const QString &address);
    void startDiscovery(void);
    void processNextPoll(void);
    void resolveServices(const QString &address, quint32 seq);
    void readNextCharacteristic(const QString &address, quint32 seq, const QList <QPair <QString, QString>> &chars, int index, bool success);
    void finishPoll(const QString &address, bool failed = false);
    void parseProperties(const QString &path, const PropertyList &properties);

private slots:

    void pollTimeout(void);
    void watchdogTimeout(void);
    void interfacesAdded(const QDBusMessage &message);
    void propertiesChanged(const QDBusMessage &message);

signals:

    void dataReceived(const QString &address, const QString &uuid, const QByteArray &data, qint16 rssi);
    void pollFailed(const QString &address);

};

#endif
