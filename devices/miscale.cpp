// TODO: !!! THIS PARSER IS WRITTEN VERY POORLY, IT WAS NEVER REVIEWED AND MUST BE REWRITTEN !!!

#include <QtEndian>
#include "miscale.h"

bool MiScale::parseData(const QString &uuid, const QByteArray &data)
{
    const Endpoint &endpoint = m_endpoints.value(DEFAULT_ENDPOINT);
    QMap <QString, QVariant> map;
    double weight;
    quint16 impedance = 0;
    bool pounds, update = false, check = false;

    if (uuid == SERVICE_UUID_MISCALE_V1 && data.length() == 10 && data.at(0) & 0x20)
    {
        weight = qFromLittleEndian <quint16> (data.constData() + 1);
        pounds = data.at(0) & 0x01;
    }
    else if (uuid == SERVICE_UUID_MISCALE_V2 && data.length() == 13 && (data.at(1) & 0xA0) == 0x20)
    {
        weight = qFromLittleEndian <quint16> (data.constData() + 11);
        pounds = data.at(0) == 0x03;

        if (data.at(1) & 0x02)
            impedance = qFromLittleEndian <quint16> (data.constData() + 9);
    }
    else
        return false;

    if (!weight)
        return false;

    map.insert("weight", pounds ? weight / 100 * 0.45359237 : weight / 200);

    if (impedance && impedance < 3000)
        map.insert("impedance", impedance);

    for (auto it = map.begin(); it != map.end(); it++)
    {
        if (addExpose(it.key()))
            update = true;

        if (endpoint->properties().value(it.key()) == it.value())
            continue;

        endpoint->properties().insert(it.key(), it.value());
        check = true;
    }

    if (update)
        emit deviceUpdated(this);

    if (check)
        emit endpointUpdated(this);

    return check;
}
