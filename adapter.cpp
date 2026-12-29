#include <QDateTime>
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusVariant>
#include <QDBusReply>
#include "adapter.h"
#include "device.h"
#include "logger.h"

Adapter::Adapter(QSettings *config, QObject *parent) :
    QObject(parent),
    m_bus(QDBusConnection::systemBus()),
    m_pollTimer(new QTimer(this)),
    m_watchdogTimer(new QTimer(this)),
    m_pollSeq(0),
    m_lastActivity(QDateTime::currentSecsSinceEpoch())
{
    qDBusRegisterMetaType <PropertyList> ();
    qDBusRegisterMetaType <InterfaceList> ();
    qDBusRegisterMetaType <ManagedObjectList> ();

    m_path = QString("/org/bluez/%1").arg(config->value("ble/adapter", "hci0").toString());
    m_debug = config->value("ble/debug", false).toBool();

    m_pollTimer->setSingleShot(true);
    connect(m_pollTimer, &QTimer::timeout, this, &Adapter::pollTimeout);

    connect(m_watchdogTimer, &QTimer::timeout, this, &Adapter::watchdogTimeout);
    m_watchdogTimer->start(180000);

    m_bus.connect("org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", this, SLOT(interfacesAdded(QDBusMessage)));
    m_bus.connect("org.bluez", QString(), "org.freedesktop.DBus.Properties", "PropertiesChanged", this, SLOT(propertiesChanged(QDBusMessage)));

    startDiscovery();
}

QString Adapter::devicePath(const QString &address)
{
    return QString("%1/dev_%2").arg(m_path, QString(address).toUpper().replace(':', '_'));
}

void Adapter::pollDevice(const QString &address)
{
    if (m_currentPoll == address || m_pollQueue.contains(address))
        return;

    m_pollQueue.enqueue(address);

    if (m_currentPoll.isEmpty())
        processNextPoll();
}

void Adapter::processNextPoll(void)
{
    if (!m_currentPoll.isEmpty() || m_pollQueue.isEmpty())
        return;

    QString address = m_pollQueue.dequeue();
    QString devPath = devicePath(address);
    QDBusInterface manager("org.bluez", "/", "org.freedesktop.DBus.ObjectManager", m_bus);

    if (!manager.isValid())
    {
        emit pollFailed(address);
        processNextPoll();
        return;
    }

    quint32 seq = ++m_pollSeq;
    m_currentPoll = address;
    m_pollTimer->start(10000);

    QDBusPendingCall call = manager.asyncCall("GetManagedObjects");
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, address, devPath, seq](QDBusPendingCallWatcher *w)
    {
        QDBusPendingReply <ManagedObjectList> reply = *w;
        w->deleteLater();

        if (m_currentPoll != address || m_pollSeq != seq)
            return;

        if (!reply.isValid() || !reply.value().contains(QDBusObjectPath(devPath)))
        {
            finishPoll(address, true);
            return;
        }

        InterfaceList interfaces = reply.value().value(QDBusObjectPath(devPath));
        PropertyList devProps = interfaces.value("org.bluez.Device1");

        if (devProps.isEmpty())
        {
            finishPoll(address, true);
            return;
        }

        if (devProps.value("ServicesResolved").toBool())
        {
            resolveServices(address, seq);
            return;
        }

        QDBusInterface device("org.bluez", devPath, "org.bluez.Device1", m_bus);
        if (!device.isValid())
        {
            finishPoll(address, true);
            return;
        }

        logDebug(m_debug) << "Connecting to" << address << "for GATT poll...";
        QDBusPendingCall connCall = device.asyncCall("Connect");
        QDBusPendingCallWatcher *connWatcher = new QDBusPendingCallWatcher(connCall, this);

        connect(connWatcher, &QDBusPendingCallWatcher::finished, this, [this, address, seq](QDBusPendingCallWatcher *cw)
        {
            QDBusPendingReply <> connReply = *cw;
            cw->deleteLater();

            if (m_currentPoll != address || m_pollSeq != seq)
                return;

            if (connReply.isError())
            {
                logDebug(m_debug) << "GATT connect to" << address << "failed:" << connReply.error().message();
                finishPoll(address, true);
                return;
            }

            logDebug(m_debug) << "Connected to" << address << ", waiting for ServicesResolved...";
        });
    });
}

void Adapter::resolveServices(const QString &address, quint32 seq)
{
    QString devPath = devicePath(address);
    QDBusInterface manager("org.bluez", "/", "org.freedesktop.DBus.ObjectManager", m_bus);

    if (!manager.isValid())
    {
        finishPoll(address, true);
        return;
    }

    logDebug(m_debug) << "Reading GATT characteristics for" << address;

    QDBusPendingCall call = manager.asyncCall("GetManagedObjects");
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, address, devPath, seq](QDBusPendingCallWatcher *w)
    {
        QDBusPendingReply <ManagedObjectList> reply = *w;
        w->deleteLater();

        if (m_currentPoll != address || m_pollSeq != seq)
            return;

        if (!reply.isValid())
        {
            finishPoll(address, true);
            return;
        }

        QList <QPair <QString, QString>> chars;
        const ManagedObjectList &objects = reply.value();

        for (auto it = objects.begin(); it != objects.end(); it++)
        {
            QString objPath = it.key().path();

            if (!objPath.startsWith(devPath + "/") || !it.value().contains("org.bluez.GattCharacteristic1"))
                continue;

            PropertyList charProps = it.value().value("org.bluez.GattCharacteristic1");
            QString uuid = charProps.value("UUID").toString().toLower();

            if (uuid == CHAR_UUID_MCLH09_BATTERY || uuid == CHAR_UUID_MCLH09_DATA)
                chars.append(qMakePair(objPath, uuid));
        }

        if (chars.isEmpty())
        {
            logDebug(m_debug) << "No matching GATT characteristics found for" << address;
            finishPoll(address, true);
            return;
        }

        readNextCharacteristic(address, seq, chars, 0, false);
    });
}

void Adapter::readNextCharacteristic(const QString &address, quint32 seq, const QList <QPair <QString, QString>> &chars, int index, bool success)
{
    if (m_currentPoll != address || m_pollSeq != seq)
        return;

    if (index >= chars.size())
    {
        finishPoll(address, !success);
        return;
    }

    const QString &objPath = chars.at(index).first;
    const QString &uuid = chars.at(index).second;
    QDBusInterface characteristic("org.bluez", objPath, "org.bluez.GattCharacteristic1", m_bus);

    if (!characteristic.isValid())
    {
        readNextCharacteristic(address, seq, chars, index + 1, success);
        return;
    }

    QDBusPendingCall call = characteristic.asyncCall("ReadValue", PropertyList());
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, address, seq, chars, index, uuid, success](QDBusPendingCallWatcher *w)
    {
        QDBusPendingReply <QByteArray> valReply = *w;
        w->deleteLater();

        if (m_currentPoll != address || m_pollSeq != seq)
            return;

        bool readOk = success;

        if (valReply.isValid())
        {
            readOk = true;
            logDebug(m_debug) << "Device" << address << "GATT char" << uuid << "read:" << valReply.value().toHex(':');
            emit dataReceived(address, uuid, valReply.value(), 0);
        }
        else
        {
            logDebug(m_debug) << "Device" << address << "GATT char" << uuid << "read error:" << valReply.error().message();
        }

        readNextCharacteristic(address, seq, chars, index + 1, readOk);
    });
}

void Adapter::finishPoll(const QString &address, bool failed)
{
    if (m_currentPoll != address)
        return;

    m_pollTimer->stop();
    m_currentPoll.clear();
    m_lastActivity = QDateTime::currentSecsSinceEpoch();

    QDBusInterface device("org.bluez", devicePath(address), "org.bluez.Device1", m_bus);
    if (device.isValid())
        device.asyncCall("Disconnect");

    if (failed)
        emit pollFailed(address);

    processNextPoll();
}

void Adapter::pollTimeout(void)
{
    if (m_currentPoll.isEmpty())
        return;

    logDebug(m_debug) << "GATT poll timeout for" << m_currentPoll;
    finishPoll(m_currentPoll, true);
}

void Adapter::watchdogTimeout(void)
{
    qint64 now = QDateTime::currentSecsSinceEpoch();

    if (!m_currentPoll.isEmpty() || now - m_lastActivity < 900)
        return;

    logDebug(m_debug) << "Adapter" << m_path << "discovery stalled, restarting...";
    m_lastActivity = now;

    QDBusInterface interface("org.bluez", m_path, "org.bluez.Adapter1", m_bus);
    if (!interface.isValid())
        return;

    QDBusPendingCall call = interface.asyncCall("StopDiscovery");
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w)
    {
        w->deleteLater();
        QTimer::singleShot(1000, this, [this]() { startDiscovery(); });
    });
}

void Adapter::startDiscovery(void)
{
    QDBusInterface interface("org.bluez", m_path, "org.bluez.Adapter1", m_bus);

    if (!interface.isValid())
        return;

    QDBusPendingCall filterCall = interface.asyncCall("SetDiscoveryFilter", PropertyList {{"Transport", QString("le")}, {"DuplicateData", true}});
    QDBusPendingCallWatcher *filterWatcher = new QDBusPendingCallWatcher(filterCall, this);

    connect(filterWatcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *fw)
    {
        fw->deleteLater();

        QDBusInterface iface("org.bluez", m_path, "org.bluez.Adapter1", m_bus);
        if (!iface.isValid())
            return;

        QDBusPendingCall call = iface.asyncCall("StartDiscovery");
        QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);

        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w)
        {
            QDBusPendingReply <> reply = *w;
            w->deleteLater();

            if (reply.isError())
            {
                if (reply.error().name() != "org.bluez.Error.InProgress")
                {
                    logWarning << "Adapter" << m_path << "discovery start failed:" << reply.error().message();
                    QTimer::singleShot(15000, this, [this]() { startDiscovery(); });
                }

                return;
            }

            logInfo << "Adapter" << m_path << "discovery started";
        });
    });
}

void Adapter::parseProperties(const QString &path, const PropertyList &properties)
{
    PropertyList serviceData = qdbus_cast <PropertyList> (properties.value("ServiceData"));
    QString name = properties.value("Name").toString();
    QString address;
    qint16 rssi;

    if (!path.startsWith(QString("%1/").arg(m_path)))
        return;

    m_lastActivity = QDateTime::currentSecsSinceEpoch();
    address = path.mid(path.lastIndexOf('/') + 5).replace('_', ':').toLower();
    rssi = static_cast <qint16> (properties.value("RSSI").toInt());

    if (!name.isEmpty())
    {
        m_names.insert(address, name);
    }
    else if (m_names.contains(address))
    {
        name = m_names.value(address);
    }
    else
    {
        m_names.insert(address, QString());
        QDBusInterface propIface("org.bluez", path, "org.freedesktop.DBus.Properties", m_bus);
        if (propIface.isValid())
        {
            QDBusPendingCall call = propIface.asyncCall("Get", QString("org.bluez.Device1"), QString("Name"));
            QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);

            connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, address, rssi](QDBusPendingCallWatcher *w)
            {
                QDBusPendingReply <QDBusVariant> reply = *w;
                w->deleteLater();

                if (reply.isValid())
                {
                    QString cachedName = reply.value().variant().toString();
                    if (!cachedName.isEmpty())
                    {
                        m_names.insert(address, cachedName);
                        if (cachedName == "MCLH-09")
                            emit dataReceived(address, SERVICE_UUID_MCLH09, QByteArray(), rssi);
                    }
                }
            });
        }
    }

    if (name == "MCLH-09")
    {
        emit dataReceived(address, SERVICE_UUID_MCLH09, QByteArray(), rssi);
        return;
    }

    if (serviceData.isEmpty())
    {
        if (rssi)
            emit dataReceived(address, QString(), QByteArray(), rssi);

        return;
    }

    for (auto it = serviceData.begin(); it != serviceData.end(); it++)
    {
        QByteArray data = it.value().toByteArray();
        logDebug(m_debug) << "Device" << address << "service data" << it.key() << "received:" << data.toHex(':');
        emit dataReceived(address, it.key(), data, rssi);
    }
}

void Adapter::interfacesAdded(const QDBusMessage &message)
{
    QString path = message.arguments().value(0).value <QDBusObjectPath> ().path();
    InterfaceList interfaces = qdbus_cast <InterfaceList> (message.arguments().value(1));

    if (path == m_path && interfaces.contains("org.bluez.Adapter1"))
    {
        startDiscovery();
        return;
    }

    parseProperties(path, interfaces.value("org.bluez.Device1"));
}

void Adapter::propertiesChanged(const QDBusMessage &message)
{
    QString name = message.arguments().value(0).toString();
    PropertyList properties = qdbus_cast <PropertyList> (message.arguments().value(1));

    if (name == "org.bluez.Adapter1" && message.path() == m_path)
    {
        if (properties.value("Powered").toBool() || (properties.contains("Discovering") && !properties.value("Discovering").toBool() && m_currentPoll.isEmpty()))
            startDiscovery();

        return;
    }

    if (name != "org.bluez.Device1")
        return;

    if (properties.value("ServicesResolved").toBool())
    {
        QString address = message.path().mid(message.path().lastIndexOf('/') + 5).replace('_', ':').toLower();
        if (m_currentPoll == address)
        {
            resolveServices(address, m_pollSeq);
            return;
        }
    }

    parseProperties(message.path(), properties);
}