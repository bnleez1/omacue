#include "portalfilepicker.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingReply>
#include <QUrl>
#include <QUuid>

namespace {

const char kPortalService[] = "org.freedesktop.portal.Desktop";
const char kPortalPath[] = "/org/freedesktop/portal/desktop";
const char kFileChooserIface[] = "org.freedesktop.portal.FileChooser";
const char kRequestIface[] = "org.freedesktop.portal.Request";

QString expectedRequestPath(const QDBusConnection &bus, const QString &token) {
    QString sender = bus.baseService();
    if (sender.startsWith(':'))
        sender.remove(0, 1);
    sender.replace('.', '_');
    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
}

} // namespace

PortalFilePicker::PortalFilePicker(QObject *parent)
    : FilePicker(parent),
      m_serviceWatcher(new QDBusServiceWatcher(
          QString::fromLatin1(kPortalService),
          QDBusConnection::sessionBus(),
          QDBusServiceWatcher::WatchForUnregistration,
          this)) {
    connect(m_serviceWatcher, &QDBusServiceWatcher::serviceUnregistered,
            this, &PortalFilePicker::handleServiceUnregistered);
}

PortalFilePicker::~PortalFilePicker() {
    finishRequest();
}

void PortalFilePicker::openFile(const QString &title) {
    startRequest(Mode::Open, QStringLiteral("OpenFile"), title, {});
}

void PortalFilePicker::saveFile(const QString &title, const QString &suggestedName) {
    QVariantMap options;
    if (!suggestedName.isEmpty())
        options.insert(QStringLiteral("current_name"), suggestedName);
    startRequest(Mode::Save, QStringLiteral("SaveFile"), title, options);
}

void PortalFilePicker::startRequest(Mode mode, const QString &method, const QString &title,
                                    const QVariantMap &extraOptions) {
    if (m_mode != Mode::None)
        finishRequest();

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit failed(tr("Could not connect to the desktop session bus."));
        return;
    }

    const QString token = QStringLiteral("omacue_%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    m_mode = mode;
    m_requestPath = expectedRequestPath(bus, token);

    bus.connect(QString::fromLatin1(kPortalService),
                m_requestPath,
                QString::fromLatin1(kRequestIface),
                QStringLiteral("Response"),
                this,
                SLOT(handlePortalResponse(uint,QVariantMap)));

    QVariantMap options = extraOptions;
    options.insert(QStringLiteral("handle_token"), token);

    QDBusMessage call = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalService),
        QString::fromLatin1(kPortalPath),
        QString::fromLatin1(kFileChooserIface),
        method);
    call << QString() << title << options;

    m_pendingCall = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
    connect(m_pendingCall, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *watcher) {
        if (watcher != m_pendingCall) {
            watcher->deleteLater();
            return;
        }
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        m_pendingCall = nullptr;
        watcher->deleteLater();

        if (reply.isError()) {
            const QString errorText = reply.error().message();
            finishRequest();
            emit failed(tr("File chooser unavailable: %1").arg(errorText));
            return;
        }

        const QString actualPath = reply.value().path();
        if (!actualPath.isEmpty() && actualPath != m_requestPath) {
            QDBusConnection bus = QDBusConnection::sessionBus();
            bus.disconnect(QString::fromLatin1(kPortalService),
                           m_requestPath,
                           QString::fromLatin1(kRequestIface),
                           QStringLiteral("Response"),
                           this,
                           SLOT(handlePortalResponse(uint,QVariantMap)));
            m_requestPath = actualPath;
            bus.connect(QString::fromLatin1(kPortalService),
                        m_requestPath,
                        QString::fromLatin1(kRequestIface),
                        QStringLiteral("Response"),
                        this,
                        SLOT(handlePortalResponse(uint,QVariantMap)));
        }
    });
}

void PortalFilePicker::handlePortalResponse(uint response, const QVariantMap &results) {
    const Mode finishedMode = m_mode;
    finishRequest();

    if (response != 0) {
        emit canceled();
        return;
    }

    const QStringList uris = results.value(QStringLiteral("uris")).toStringList();
    if (uris.isEmpty()) {
        emit canceled();
        return;
    }

    const QUrl url(uris.constFirst());
    const QString localPath = url.isLocalFile() ? url.toLocalFile() : uris.constFirst();
    if (finishedMode == Mode::Open)
        emit fileOpened(localPath);
    else if (finishedMode == Mode::Save)
        emit fileSaved(localPath);
}

void PortalFilePicker::handleServiceUnregistered(const QString &) {
    if (m_mode == Mode::None)
        return;
    finishRequest();
    emit failed(tr("The desktop file chooser closed unexpectedly."));
}

void PortalFilePicker::finishRequest() {
    if (m_pendingCall) {
        m_pendingCall->deleteLater();
        m_pendingCall = nullptr;
    }
    if (!m_requestPath.isEmpty()) {
        QDBusConnection::sessionBus().disconnect(
            QString::fromLatin1(kPortalService),
            m_requestPath,
            QString::fromLatin1(kRequestIface),
            QStringLiteral("Response"),
            this,
            SLOT(handlePortalResponse(uint,QVariantMap)));
        m_requestPath.clear();
    }
    m_mode = Mode::None;
}
