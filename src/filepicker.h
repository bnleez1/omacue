#pragma once

#include <QObject>
#include <QString>

class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    ~FilePicker() override = default;

    virtual void openFile(const QString &title) = 0;
    virtual void saveFile(const QString &title, const QString &suggestedName) = 0;

signals:
    void fileOpened(const QString &path);
    void fileSaved(const QString &path);
    void canceled();
    void failed(const QString &message);
};
