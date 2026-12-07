#include "TuyaQrCode.h"

#include <QPainter>
#include <QVector>

#include <array>

namespace {
constexpr int kVersion = 5;
constexpr int kSize = 17 + 4 * kVersion;
constexpr int kDataCodewords = 108;
constexpr int kEccCodewords = 26;

using Matrix = std::array<std::array<bool, kSize>, kSize>;

quint8 multiply(quint8 x, quint8 y)
{
    quint8 z = 0;
    for (int i = 7; i >= 0; --i) {
        z = static_cast<quint8>((z << 1) ^ ((z >> 7) * 0x1D));
        z ^= static_cast<quint8>(((y >> i) & 1) * x);
    }
    return z;
}

QVector<quint8> reedSolomonDivisor()
{
    QVector<quint8> result(kEccCodewords);
    result[kEccCodewords - 1] = 1;
    quint8 root = 1;
    for (int i = 0; i < kEccCodewords; ++i) {
        for (int j = 0; j < result.size(); ++j) {
            result[j] = multiply(result[j], root);
            if (j + 1 < result.size())
                result[j] ^= result[j + 1];
        }
        root = multiply(root, 2);
    }
    return result;
}

QVector<quint8> addErrorCorrection(const QVector<quint8> &data)
{
    const QVector<quint8> divisor = reedSolomonDivisor();
    QVector<quint8> remainder(kEccCodewords);
    for (quint8 byte : data) {
        const quint8 factor = byte ^ remainder[0];
        remainder.removeFirst();
        remainder.append(0);
        for (int i = 0; i < remainder.size(); ++i)
            remainder[i] ^= multiply(divisor[i], factor);
    }
    QVector<quint8> result = data;
    result += remainder;
    return result;
}

void setFunction(Matrix &modules, Matrix &function, int x, int y, bool dark)
{
    modules[y][x] = dark;
    function[y][x] = true;
}

void drawFinder(Matrix &modules, Matrix &function, int centerX, int centerY)
{
    for (int dy = -4; dy <= 4; ++dy) {
        for (int dx = -4; dx <= 4; ++dx) {
            const int x = centerX + dx;
            const int y = centerY + dy;
            if (x < 0 || x >= kSize || y < 0 || y >= kSize)
                continue;
            const int distance = qMax(qAbs(dx), qAbs(dy));
            setFunction(modules, function, x, y, distance != 2 && distance != 4);
        }
    }
}

void drawAlignment(Matrix &modules, Matrix &function, int centerX, int centerY)
{
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            const int distance = qMax(qAbs(dx), qAbs(dy));
            setFunction(modules, function, centerX + dx, centerY + dy, distance != 1);
        }
    }
}

void drawFormatBits(Matrix &modules, Matrix &function)
{
    constexpr int errorCorrectionAndMask = 0b01000; // Level L, mask 0.
    int remainder = errorCorrectionAndMask;
    for (int i = 0; i < 10; ++i)
        remainder = (remainder << 1) ^ (((remainder >> 9) & 1) * 0x537);
    const int bits = ((errorCorrectionAndMask << 10) | remainder) ^ 0x5412;

    for (int i = 0; i <= 5; ++i)
        setFunction(modules, function, 8, i, ((bits >> i) & 1) != 0);
    setFunction(modules, function, 8, 7, ((bits >> 6) & 1) != 0);
    setFunction(modules, function, 8, 8, ((bits >> 7) & 1) != 0);
    setFunction(modules, function, 7, 8, ((bits >> 8) & 1) != 0);
    for (int i = 9; i < 15; ++i)
        setFunction(modules, function, 14 - i, 8, ((bits >> i) & 1) != 0);

    for (int i = 0; i < 8; ++i)
        setFunction(modules, function, kSize - 1 - i, 8, ((bits >> i) & 1) != 0);
    for (int i = 8; i < 15; ++i)
        setFunction(modules, function, 8, kSize - 15 + i, ((bits >> i) & 1) != 0);
    setFunction(modules, function, 8, kSize - 8, true);
}

bool appendBits(QVector<quint8> &bits, quint32 value, int count)
{
    if (count < 0 || count > 31)
        return false;
    for (int i = count - 1; i >= 0; --i)
        bits.append(static_cast<quint8>((value >> i) & 1));
    return true;
}

QVector<quint8> encodeData(const QByteArray &bytes)
{
    if (bytes.size() > 104)
        return {};
    QVector<quint8> bits;
    appendBits(bits, 0b0100, 4); // Byte mode.
    appendBits(bits, static_cast<quint32>(bytes.size()), 8);
    for (unsigned char byte : bytes)
        appendBits(bits, byte, 8);
    const int capacity = kDataCodewords * 8;
    appendBits(bits, 0, qMin(4, capacity - bits.size()));
    while (bits.size() % 8 != 0)
        bits.append(0);

    QVector<quint8> codewords;
    for (int i = 0; i < bits.size(); i += 8) {
        quint8 byte = 0;
        for (int bit = 0; bit < 8; ++bit)
            byte = static_cast<quint8>((byte << 1) | bits[i + bit]);
        codewords.append(byte);
    }
    for (quint8 pad : {quint8(0xEC), quint8(0x11)}) {
        while (codewords.size() < kDataCodewords) {
            codewords.append(pad);
            pad = pad == 0xEC ? 0x11 : 0xEC;
        }
    }
    return addErrorCorrection(codewords);
}

bool makeMatrix(const QByteArray &payload, Matrix &modules)
{
    const QVector<quint8> codewords = encodeData(payload);
    if (codewords.isEmpty())
        return false;

    Matrix function{};
    drawFinder(modules, function, 3, 3);
    drawFinder(modules, function, kSize - 4, 3);
    drawFinder(modules, function, 3, kSize - 4);
    drawAlignment(modules, function, 30, 30);
    for (int i = 0; i < kSize; ++i) {
        if (!function[6][i]) setFunction(modules, function, i, 6, i % 2 == 0);
        if (!function[i][6]) setFunction(modules, function, 6, i, i % 2 == 0);
    }
    drawFormatBits(modules, function);

    int bitIndex = 0;
    for (int right = kSize - 1; right >= 1; right -= 2) {
        if (right == 6)
            right = 5;
        for (int vert = 0; vert < kSize; ++vert) {
            const int y = ((right + 1) & 2) == 0 ? kSize - 1 - vert : vert;
            for (int offset = 0; offset < 2; ++offset) {
                const int x = right - offset;
                if (function[y][x])
                    continue;
                bool dark = false;
                if (bitIndex < codewords.size() * 8)
                    dark = ((codewords[bitIndex >> 3] >> (7 - (bitIndex & 7))) & 1) != 0;
                ++bitIndex;
                if ((x + y) % 2 == 0)
                    dark = !dark;
                modules[y][x] = dark;
            }
        }
    }
    return true;
}
}

QImage makeTuyaQrImage(const QString &payload)
{
    Matrix modules{};
    if (!makeMatrix(payload.toUtf8(), modules))
        return {};

    constexpr int scale = 5;
    constexpr int quietZone = 4;
    constexpr int imageSize = (kSize + quietZone * 2) * scale;
    QImage image(imageSize, imageSize, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::black);
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
            if (modules[y][x])
                painter.drawRect((x + quietZone) * scale, (y + quietZone) * scale, scale, scale);
    painter.end();
    return image;
}
