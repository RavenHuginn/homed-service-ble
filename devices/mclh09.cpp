#include <QtEndian>
#include <cmath>
#include "mclh09.h"

static const QList <double> tempInput  = {1035, 909, 668, 424, 368, 273, 159, 0};
static const QList <double> tempOutput = {68.8, 49.8, 24.3, 6.4, 1.0, -5.5, -20.5, -41.0};

static const QList <double> soilInput  = {1254, 1249, 1202, 1104, 944, 900};
static const QList <double> soilOutput = {60.0, 58.0, 54.0, 22.0, 2.0, 0.0};

static const QList <double> lumiInput  = {911, 764, 741, 706, 645, 545, 196, 117, 24, 17, 0};
static const QList <double> lumiOutput = {175300.0, 45400.0, 32100.0, 20300.0, 14760.0, 7600.0, 1200.0, 444.0, 29.0, 17.0, 0.0};

double MCLH09::interpolate(double value, const QList <double> &input, const QList <double> &output, bool limit)
{
    int i = 0;
    double result;

    if (input.size() != output.size() || input.size() < 3)
        return 0;

    while (i < input.size() - 2 && value < input.at(i + 1))
        i++;

    result = (output.at(i) - output.at(i + 1)) * (value - input.at(i + 1)) / (input.at(i) - input.at(i + 1)) + output.at(i + 1);

    if (limit)
    {
        double minVal = output.last();
        double maxVal = output.first();
        return result < minVal ? minVal : (result > maxVal ? maxVal : result);
    }

    return result;
}

bool MCLH09::parseData(const QString &uuid, const QByteArray &data)
{
    const Endpoint &endpoint = m_endpoints.value(DEFAULT_ENDPOINT);
    QList <QString> names;
    QList <QVariant> values;
    bool update = false, check = false;

    if (uuid == CHAR_UUID_MCLH09_BATTERY && data.size() >= 1)
    {
        names.append("battery");
        values.append(static_cast <quint8> (data.at(0)));
    }
    else if (uuid == CHAR_UUID_MCLH09_DATA && data.size() >= 8)
    {
        const uchar *raw = reinterpret_cast <const uchar*> (data.constData());
        quint16 rawTemp = qFromLittleEndian <quint16> (raw);
        quint16 rawHumi = qFromLittleEndian <quint16> (raw + 2);
        quint16 rawSoil = qFromLittleEndian <quint16> (raw + 4);
        quint16 rawLumi = qFromLittleEndian <quint16> (raw + 6);

        double temp = std::round(interpolate(rawTemp, tempInput, tempOutput) * 10.0) / 10.0;
        double humi = std::round((rawHumi / 13.0) * 10.0) / 10.0;
        double soil = std::round(interpolate(rawSoil, soilInput, soilOutput, true));
        double lumi = std::round(interpolate(rawLumi, lumiInput, lumiOutput));

        names << "temperature" << "humidity" << "moisture" << "illuminance";
        values << temp << humi << soil << lumi;
    }
    else
    {
        return false;
    }

    for (int i = 0; i < names.count(); i++)
        if (addExpose(names.at(i)))
            update = true;

    if (update)
        emit deviceUpdated(this);

    for (int i = 0; i < names.count(); i++)
    {
        if (!values.at(i).isValid() || endpoint->properties().value(names.at(i)) == values.at(i))
            continue;

        endpoint->properties().insert(names.at(i), values.at(i));
        check = true;
    }

    if (check)
        emit endpointUpdated(this);

    return check;
}
