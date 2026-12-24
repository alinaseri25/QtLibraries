#ifndef AUDIOCONTROL_H
#define AUDIOCONTROL_H

#include <QObject>

/*!
 * \brief Controls the system media output volume and mute state.
 * \details
 * Each platform uses its native audio stack:
 * - Android: the Kotlin bridge `ir.feyzi.localServer.AudioControlBridge`.
 * - Windows: the Core Audio `IAudioEndpointVolume` API of the default render
 *   endpoint.
 * - Linux: PulseAudio/PipeWire (`pactl`), then PipeWire (`wpctl`), then ALSA
 *   (`amixer`), whichever is available and running.
 *
 * Operations report failure when no supported backend is available.
 */
class AudioControl : public QObject
{
    Q_OBJECT

public:
    explicit AudioControl(QObject *parent = nullptr);

    /*! \brief Returns true when system output volume control is supported. */
    static bool isSupported();

    /*! \brief Raises the output volume by one step. */
    Q_INVOKABLE bool increaseVolume();

    /*! \brief Lowers the output volume by one step. */
    Q_INVOKABLE bool decreaseVolume();

    /*! \brief Mutes or unmutes the output. */
    Q_INVOKABLE bool setMuted(bool muted);

    /*! \brief Toggles the output mute state. */
    Q_INVOKABLE bool toggleMute();

    /*! \brief Returns the current output volume as a percentage (0-100), or -1. */
    Q_INVOKABLE int currentVolume() const;

    /*! \brief Returns true when the output is muted. */
    Q_INVOKABLE bool isMuted() const;
};

#endif // AUDIOCONTROL_H
