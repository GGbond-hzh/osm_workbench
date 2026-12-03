#include "ui/dialogs/batchprocessdialog.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QPushButton>
#include <QTreeWidget>
#include <QtTest>

class TestBatchProcessDialog : public QObject
{
    Q_OBJECT

private slots:
    void selectsLayersAndRenders();
};

void TestBatchProcessDialog::selectsLayersAndRenders()
{
    QApplication::setFont(QFont(QStringLiteral("Microsoft YaHei"), 9));
    QVector<BatchLayerInput> layers;
    for (const QString &path : {QStringLiteral(SAMPLE_OSM_PATH),
                                QStringLiteral(TOPOLOGY_SAMPLE_PATH)}) {
        BatchLayerInput input;
        input.layerId = QFileInfo(path).absoluteFilePath();
        input.displayName = QFileInfo(path).fileName();
        input.sourcePath = path;
        layers.append(input);
    }

    app::BatchProcessDialog dialog(layers);
    dialog.resize(920, 760);
    dialog.show();
    QCoreApplication::processEvents();

    auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("BatchLayerTree"));
    QVERIFY(tree);
    QCOMPARE(tree->topLevelItemCount(), 2);
    auto *start = dialog.findChild<QPushButton *>(QStringLiteral("BatchStart"));
    QVERIFY(start);
    QVERIFY(start->isEnabled());

    auto *none = dialog.findChild<QPushButton *>(QStringLiteral("BatchSelectNone"));
    QVERIFY(none);
    none->click();
    QVERIFY(!start->isEnabled());
    auto *all = dialog.findChild<QPushButton *>(QStringLiteral("BatchSelectAll"));
    QVERIFY(all);
    all->click();
    QVERIFY(start->isEnabled());

    const QString artifacts = qEnvironmentVariable("OSM_WB_TEST_ARTIFACT_DIR");
    if (!artifacts.isEmpty()) {
        QVERIFY(QDir().mkpath(artifacts));
        QVERIFY(dialog.grab().save(
            QDir(artifacts).filePath(QStringLiteral("batch-process-dialog.png"))));
    }
}

QTEST_MAIN(TestBatchProcessDialog)
#include "tst_batchprocessdialog.moc"
