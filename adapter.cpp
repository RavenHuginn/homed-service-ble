#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QTimer>
#include "adapter.h"
#include "device.h"
#include "logger.h"

Adapter::Adapter(QSettings *config, QObject *parent) : QObject(parent), m_bus(QDBusConnection::systemBus())
{
    qDBusRegisterMetaType <PropertyList> ();
    qDBusRegisterMetaType <InterfaceList> ();
    qDBusRegisterMetaType <ManagedObjectList> ();

    m_path = QString("/org/bluez/%1").arg(config->value("ble/adapter", "hci0").toString());
    m_debug = config->value("ble/debug", false).toBool();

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
    QString devPath = devicePath(address);
    QDBusInterface device("org.bluez", devPath, "org.bluez.Device1", m_bus);

    if (!device.isValid() || m_polling.contains(address))
        return;

    m_polling.insert(address);
    logDebug(m_debug) << "Connecting to" << address << "for GATT poll...";

    QDBusPendingCall call = device.asyncCall("Connect");
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(call, this);

    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, address, devPath](QDBusPendingCallWatcher *w)
    {
        QDBusPendingReply <> reply = *w;
        w->deleteLater();

        if (reply.isError())
        {
            logDebug(m_debug) << "GATT connect to" << address << "failed:" << reply.error().message();
            m_polling.remove(address);
            return;
        }

        // Даем BlueZ 1.5 сек на завершение Service Discovery (ServicesResolved)
        QTimer::singleShot(1500, this, [this, address]() { readCharacteristics(address); });
    });
}

void Adapter::readCharacteristics(const QString &address)
{
    QString devPath = devicePath(address);
    QDBusInterface manager("org.bluez", "/", "org.freedesktop.DBus.ObjectManager", m_bus);
    QDBusReply <ManagedObjectList> reply = manager.call("GetManagedObjects");

    if (reply.isValid())
    {
        const ManagedObjectList &objects = reply.value();

        for (auto it = objects.begin(); it != objects.end(); it++)
        {
            QString objPath = it.key().path();

            if (!objPath.startsWith(devPath + "/") || !it.value().contains("org.bluez.GattCharacteristic1"))
                continue;

            PropertyList charProps = it.value().value("org.bluez.GattCharacteristic1");
            QString uuid = charProps.value("UUID").toString().toLower();

            if (uuid != CHAR_UUID_MCLH09_BATTERY && uuid != CHAR_UUID_MCLH09_DATA)
                continue;

            QDBusInterface characteristic("org.bluez", objPath, "org.bluez.GattCharacteristic1", m_bus);
            QDBusReply <QByteArray> valReply = characteristic.call("ReadValue", PropertyList());

            if (valReply.isValid())
            {
                logDebug(m_debug) << "Device" << address << "GATT char" << uuid << "read:" << valReply.value().toHex(':');
                emit dataReceived(address, uuid, valReply.value(), 0);
            }
        }
    }

    QDBusInterface device("org.bluez", devPath, "org.bluez.Device1", m_bus);
    device.asyncCall("Disconnect");
    m_polling.remove(address);
}

void Adapter::startDiscovery(void)
{
    QDBusInterface interface("org.bluez", m_path, "org.bluez.Adapter1", m_bus);
    QDBusMessage reply;

    interface.call("SetDiscoveryFilter", PropertyList {{"Transport", QString("le")}, {"DuplicateData", true}});
    reply = interface.call("StartDiscovery");

    if (reply.type() == QDBusMessage::ErrorMessage)
    {
        if (reply.errorName() != "org.bluez.Error.InProgress")
            logWarning << "Adapter" << m_path << "discovery start failed:" << reply.errorMessage();

        return;
    }

    logInfo << "Adapter" << m_path << "discovery started";
}

void Adapter::parseProperties(const QString &path, const PropertyList &properties)
{
    PropertyList serviceData = qdbus_cast <PropertyList> (properties.value("ServiceData"));
    QString name = properties.value("Name").toString();
    QString address;
    qint16 rssi;

    if (!path.startsWith(QString("%1/").arg(m_path)))
        return;

    address = path.mid(path.lastIndexOf('/') + 5).replace('_', ':').toLower();
    rssi = static_cast <qint16> (properties.value("RSSI").toInt());

    if (name == "MCLH-09")
        emit dataReceived(address, SERVICE_UUID_MCLH09, QByteArray(), rssi);

    if (serviceData.isEmpty())
        return;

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

    if (name == "org.bluez.Adapter1" && message.path() == m_path && properties.value("Powered").toBool())
    {
        startDiscovery();
        return;
    }

    if (name != "org.bluez.Device1")
        return;

    parseProperties(message.path(), properties);
}
