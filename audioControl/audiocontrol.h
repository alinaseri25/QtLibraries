#ifndef AUDIOCONTROL_H
#define AUDIOCONTROL_H

#include <QObject>

/*!
 * \brief Controls the Android media output stream.
 * \details
 * Volume and mute operations are forwarded to the Kotlin bridge
 * `ir.feyzi.localServer.AudioControlBridge`. On non-Android platforms the
 * operations report failure because there is no equivalent system stream.
 */
class AudioControl : public QObject
{
    Q_OBJECT

public:
    explicit AudioControl(QObject *parent = nullptr);

    /*! \brief Returns true when system output volume control is supported. */
    static bool isSupported();

    /*! \brief Raises the media stream volume by one step. */
    Q_INVOKABLE bool increaseVolume();

    /*! \brief Lowers the media stream volume by one step. */
    Q_INVOKABLE bool decreaseVolume();

    /*! \brief Mutes or unmutes the media stream. */
    Q_INVOKABLE bool setMuted(bool muted);

    /*! \brief Toggles the media stream mute state. */
    Q_INVOKABLE bool toggleMute();

    /*! \brief Returns the current media stream volume index. */
    Q_INVOKABLE int currentVolume() const;

    /*! \brief Returns true when the media stream is muted. */
    Q_INVOKABLE bool isMuted() const;
};

#endif // AUDIOCONTROL_H
