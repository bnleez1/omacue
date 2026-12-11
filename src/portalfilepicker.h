#pragma once

#include "filepicker.h"

#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QVariantMap>

// Opens and saves files through xdg-desktop-portal over D-Bus so the app always
// uses the desktop's native file chooser without touching Qt platform themes.
class PortalFilePicker : public FilePicker {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    ~PortalFilePicker() override;

    void openFile(const QString &title) override;
    void saveFile(const QString &title, const QString &suggestedName) override;

private slots:
    void handlePortalResponse(uint response, const QVariantMap &results);
    void handleServiceUnregistered(const QString &service);

private:
    enum class Mode { None, Open, Save };

    void startRequest(Mode mode, const QString &method, const QString &title, const QVariantMap &extraOptions);
    void finishRequest();

    Mode m_mode = Mode::None;
    QString m_requestPath;
    QDBusServiceWatcher *m_serviceWatcher = nullptr;
    QDBusPendingCallWatcher *m_pendingCall = nullptr;
};
