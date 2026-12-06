#include <KAbstractFileItemActionPlugin>
#include <KFileItemListProperties>
#include <KPluginFactory>
#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QProcess>
#include <QUrl>
#include <QWidget>

#ifndef DRIVE_PROGRAM
#define DRIVE_PROGRAM "drive"
#endif

// Dolphin context menu actions for folders under the Drive mount: pins and unpins through `drive`.
// A static kio/servicemenus .desktop file cannot restrict itself to a directory prefix, so this
// KFileItemAction plugin checks DRIVE_MOUNT before offering any actions.
class DrivePinAction : public KAbstractFileItemActionPlugin
{
    Q_OBJECT

public:
    DrivePinAction(QObject *parent, const QVariantList &)
        : KAbstractFileItemActionPlugin(parent)
    {
    }

    QList<QAction *> actions(const KFileItemListProperties &fileItemInfos, QWidget *parentWidget) override
    {
        if (!fileItemInfos.isLocal() || !fileItemInfos.isDirectory()) {
            return {};
        }
        const QList<QUrl> urls = fileItemInfos.urlList();
        if (urls.isEmpty()) {
            return {};
        }

        QString mount = qEnvironmentVariable("DRIVE_MOUNT");
        if (mount.isEmpty()) {
            mount = QDir::homePath() + QStringLiteral("/Drive");
        }
        mount = stripTrailingSlashes(QDir::cleanPath(mount));
        const QString canonicalMount = stripTrailingSlashes(QFileInfo(mount).canonicalFilePath());

        QStringList folders;
        folders.reserve(urls.size());
        for (const QUrl &url : urls) {
            const QString local = url.toLocalFile();
            if (local.isEmpty()) {
                return {};
            }
            const QFileInfo info(local);
            if (!info.isDir()) {
                return {};
            }
            const QString cleaned = stripTrailingSlashes(QDir::cleanPath(local));
            const bool underDeclared = !mount.isEmpty() && cleaned.startsWith(mount + QLatin1Char('/'));
            const QString canonical = stripTrailingSlashes(info.canonicalFilePath());
            const bool underCanonical = !canonicalMount.isEmpty() && !canonical.isEmpty()
                && canonical.startsWith(canonicalMount + QLatin1Char('/'));
            if (!underDeclared && !underCanonical) {
                return {};
            }
            folders.append(underDeclared ? cleaned : canonical);
        }

        QObject *owner = parentWidget ? static_cast<QObject *>(parentWidget) : static_cast<QObject *>(this);
        auto *pin = new QAction(QIcon::fromTheme(QStringLiteral("folder-download")), QStringLiteral("Keep downloaded"), owner);
        connect(pin, &QAction::triggered, this, [this, folders]() { run(QStringLiteral("pin"), folders); });

        auto *unpin = new QAction(QIcon::fromTheme(QStringLiteral("folder")), QStringLiteral("Do not keep downloaded"), owner);
        connect(unpin, &QAction::triggered, this, [this, folders]() { run(QStringLiteral("unpin"), folders); });

        return {pin, unpin};
    }

private:
    static QString stripTrailingSlashes(QString path)
    {
        while (path.size() > 1 && path.endsWith(QLatin1Char('/'))) {
            path.chop(1);
        }
        return path;
    }

    void run(const QString &command, const QStringList &folders)
    {
        // UTF-8 literal (not UTF-16 QStringLiteral) so Nix retains the runtime store reference to `drive`.
        const QString program = QString::fromUtf8(DRIVE_PROGRAM);
        for (const QString &folder : folders) {
            if (!QProcess::startDetached(program, {command, folder})) {
                Q_EMIT error(QStringLiteral("Could not run %1 %2 %3").arg(program, command, folder));
            }
        }
    }
};

K_PLUGIN_CLASS_WITH_JSON(DrivePinAction, "drive-pin.json")

#include "DrivePinAction.moc"
