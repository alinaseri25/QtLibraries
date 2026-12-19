#include "camera.h"

Camera::Camera(QObject *parent)
    : QObject{parent}
{
    captureSession.setParent(this);
    selectedCamera = 0;
    fillCameraList();
}

Camera::~Camera()
{
    stopCamera();
}

void Camera::setVideoSink(QVideoSink *_sink)
{
    if(videoSink != nullptr)
    {
        disconnect(videoSink, &QVideoSink::videoFrameChanged,this, &Camera::processFrame);
        if(_sink != videoSink)
        {
            videoSink->deleteLater();
            videoSink = nullptr;
        }
    }
    if(_sink ==  nullptr)
    {
        _sink = new QVideoSink(nullptr);
    }
    videoSink = _sink;
    connect(videoSink, &QVideoSink::videoFrameChanged,this, &Camera::processFrame);
}

void Camera::startCamera()
{
    if(cameraState != Starting)
    {
        return;
    }
    if(selectedCamera != -1)
    {
        if (camera) camera->start();
    }
    else if(mediaPlayerUrl != QUrl(QString("")))
    {
        mediaPlayer->play();
        setCameraState(CameraState::Running);
    }
    cameraFrame.inProgress = false;
}

void Camera::pauseCamera()
{
    if(cameraState != Running)
    {
        return;
    }
    if(selectedCamera != -1)
    {
        camera->stop();
        setCameraState(CameraState::Starting);
    }
    else if(mediaPlayerUrl != QUrl(QString("")))
    {
        mediaPlayer->pause();
        setCameraState(CameraState::Starting);
    }
}

void Camera::stopCamera()
{
    setCameraState(Stopping);
    if(frameCounter != nullptr)
    {
        frameCounter->stop();
        frameCounter->deleteLater();
        frameCounter = nullptr;
    }
    if(camera != nullptr)
    {
        disconnect(camera, nullptr, this, nullptr);
        camera->stop();
        QThread::msleep(500);
        camera->deleteLater();
        camera = nullptr;
    }
    if(mediaPlayer != nullptr)
    {
        mediaPlayer->stop();
        QThread::msleep(500);
        mediaPlayer->deleteLater();
        mediaPlayer = nullptr;
    }
    setCameraState(CameraState::Stopped);
    QThread::msleep(500);
}

void Camera::camerListRequest()
{
    fillCameraList();
    QVariantList list;
    // qDebug() << "Camera List : ";
    for (const QCameraDevice &cameraDevice : cameras) {
        QVariantMap item;
        item["description"] = cameraDevice.description();
        item["id"] = cameraDevice.id();
        item["position"] = cameraDevice.position();

        QVariantList sizes;
        for (const auto &format : cameraDevice.videoFormats()) {
            const QSize size = format.resolution();
            if (size.isValid() && !sizes.contains(size)) sizes.append(size);
        }
        item["sizes"] = sizes;
        item["deviceKey"] = QString::fromLatin1(cameraDevice.id().toHex());

        list.append(item);
    }
    emit cameraListResponse(list);
}

void Camera::cameraSelected(const QString &url, bool _autoReconnect)
{
    if(cameraState == Stopping)
    {
        return;
    }
    if(cameraState == Running)
    {
        pauseCamera();
    }
    autoReconnect = _autoReconnect;
    if(url.contains("://"))
    {
        mediaPlayerUrl = QUrl(url);
    }
    else
    {
        QFileInfo fi(url);
        if (fi.exists())
        {
            mediaPlayerUrl = QUrl::fromLocalFile(fi.absoluteFilePath());
        }
        else
        {
            mediaPlayerUrl = QUrl::fromLocalFile(url);
        }
    }
    selectedCamera = -1;
    stopCamera();
    setCameraState(CameraState::Starting);

    if(videoSink == nullptr)
    {
        setVideoSink(new QVideoSink(nullptr));
    }

#ifdef Q_OS_ANDROID
    mediaPlayer = new QMediaPlayer(nullptr);
    mediaPlayer->setVideoSink(videoSink);
    mediaPlayer->setLoops(QMediaPlayer::Infinite);
    mediaPlayer->setSource(mediaPlayerUrl);
    connect(mediaPlayer,&QMediaPlayer::errorOccurred,this,&Camera::onError);
    connect(mediaPlayer,&QMediaPlayer::mediaStatusChanged,this,&Camera::onMediaStatusChanged);
#else
    mediaPlayer = new QMediaPlayer(nullptr);
    mediaPlayer->setVideoSink(videoSink);
    mediaPlayer->setLoops(QMediaPlayer::Infinite);
    mediaPlayer->setSource(mediaPlayerUrl);
    connect(mediaPlayer,&QMediaPlayer::errorOccurred,this,&Camera::onError);
    connect(mediaPlayer,&QMediaPlayer::mediaStatusChanged,this,&Camera::onMediaStatusChanged);
#endif
    if(frameCounter == nullptr)
    {
        frameCounter = new QTimer(nullptr);
        connect(frameCounter,&QTimer::timeout,this,&Camera::onFrameCounterTimeout);
        frameCounter->setInterval(1000);
    }
    frameCounter->start();
}

void Camera::cameraSelected(int _camera, bool _autoReconnect)
{
    cameraSelected(_camera, _autoReconnect, {}, {});
}

void Camera::cameraSelected(int index, bool reconnect, const QSize &resolution, const QByteArray &expectedId)
{
    if (index < 0 || index >= cameras.size() ||
        (!expectedId.isEmpty() && cameras.at(index).id() != expectedId)) {
        setCameraState(Error);
        return;
    }
    autoReconnect = reconnect;
    if (camera || mediaPlayer) stopCamera();
    selectedCamera = index;
    mediaPlayerUrl.clear();
    if (!videoSink) setVideoSink(nullptr);
    if (!selectCamera(resolution)) { setCameraState(Error); return; }
    setCameraState(Starting);
    if(frameCounter == nullptr)
    {
        frameCounter = new QTimer(nullptr);
        connect(frameCounter,&QTimer::timeout,this,&Camera::onFrameCounterTimeout);
        frameCounter->setInterval(1000);
    }
    frameCounter->start();
}

void Camera::fillCameraList()
{
    cameras.clear();
    cameras = QMediaDevices::videoInputs();
}

bool Camera::selectCamera(const QSize &requested)
{
    QCameraDevice device = cameras[selectedCamera];

    camera = new QCamera(device);

    QList<QCameraFormat> formats = device.videoFormats();
    QCameraFormat bestFormat;
    int maxResolution = 0;

    for (const QCameraFormat &format : formats) {
        QSize resolution = format.resolution();
        int pixels = resolution.width() * resolution.height();

        // Only formats at 30 fps or higher
        if (requested.isValid()
                ? resolution == requested && (bestFormat.isNull() || format.maxFrameRate() > bestFormat.maxFrameRate())
                : format.maxFrameRate() >= 30 && pixels > maxResolution) {
            maxResolution = pixels;
            bestFormat = format;
        }
    }

    if (requested.isValid() && bestFormat.isNull()) return false;
    connect(camera, &QCamera::activeChanged, this, [this](bool active) {
        if (active && cameraState == Starting) setCameraState(Running);
        else if (!active && cameraState == Running) setCameraState(Stopped);
    });
    connect(camera, &QCamera::errorOccurred, this, [this](QCamera::Error, const QString &message) {
        setCameraState(Error, message);
    });
    if (bestFormat.isNull() == false) {
        camera->setCameraFormat(bestFormat);
    }

    captureSession.setCamera(camera);
    captureSession.setVideoSink(videoSink);
    return true;
}

void Camera::setCameraState(CameraState _state, const QString &_msg)
{
    cameraState = _state;
    QString errMessage = _msg;
    switch (cameraState) {
    case CameraState::Error:
        errMessage = _msg;
        break;
    default:
        break;
    }
    emit cameraStatusChanged(cameraState,errMessage);
}

void Camera::processFrame(const QVideoFrame &frame)
{
    FPSCounter++;

    if (cameraFrame.inProgress.load(std::memory_order_acquire))
    {
        return; // Drop frame
    }

    cameraFrame.videoFrame = frame;

    emit newFrameRecieved(&cameraFrame);
}

void Camera::onFrameCounterTimeout()
{
    if(FPS == FPSCounter)
    {
        FPSCounter = 0;
        return;
    }
    FPS = FPSCounter;
    emit reportFrameRate(FPS);
    FPSCounter = 0;
}

void Camera::onError(QMediaPlayer::Error error, const QString &errorString)
{
    setCameraState(CameraState::Error,errorString);
    if(autoReconnect)
    {
        if(selectedCamera != -1)
        {
            cameraSelected(selectedCamera,autoReconnect);
        }
        else if(mediaPlayerUrl != QUrl(QString("")))
        {
            cameraSelected(mediaPlayerUrl.toString(),autoReconnect);
        }
    }
    else
    {
        stopCamera();
    }
}

void Camera::onMediaStatusChanged(QMediaPlayer::MediaStatus status)
{
    if(status == QMediaPlayer::EndOfMedia)
    {
        // Keep file playback running until the user explicitly pauses it.
        if(mediaPlayer != nullptr && cameraState == CameraState::Running)
        {
            mediaPlayer->setPosition(0);
            mediaPlayer->play();
        }
        return;
    }
    if(status == QMediaPlayer::InvalidMedia)
    {
        setCameraState(CameraState::Error,QString("Invalid Media"));
        if(autoReconnect)
        {
            if(selectedCamera != -1)
            {
                cameraSelected(selectedCamera,autoReconnect);
            }
            else if(mediaPlayerUrl != QUrl(QString("")))
            {
                cameraSelected(mediaPlayerUrl.toString(),autoReconnect);
            }
        }
        else
        {
            stopCamera();
        }
    }
}
