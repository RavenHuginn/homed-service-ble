#ifndef ADAPTER_H
#define ADAPTER_H

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusPendingCallWatcher>
#include <QSet>
#include <QSettings>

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
    QSet <QString> m_polling;

    QString devicePath(const QString &address);
    void startDiscovery(void);
    void parseProperties(const QString &path, const PropertyList &properties);
    void readCharacteristics(const QString &address);

private slots:

    void interfacesAdded(const QDBusMessage &message);
    void propertiesChanged(const QDBusMessage &message);

signals:

    void dataReceived(const QString &address, const QString &uuid, const QByteArray &data, qint16 rssi);

};

#endif
