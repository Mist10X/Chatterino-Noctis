// SPDX-License-Identifier: MIT
#include "Test.hpp"
#include "mocks/BaseApplication.hpp"
#include "widgets/dialogs/FollowSnapshot.hpp"
#include "widgets/dialogs/FollowTransfer.hpp"

#include <QScopeGuard>
#include <QThread>
#include <QToolButton>
#include <cstring>

namespace chatterino::snapshot {
namespace {

QJsonObject checkpoint(const QString &phase, int index, int count,
                       const QString &cursor = "")
{
    return {{"phase", phase}, {"index", index}, {"count", count},
            {"cursor", cursor}, {"remaining", maxDurationSeconds}};
}

QJsonObject page(int first, int size, int total, const QString &cursor = "")
{
    QJsonArray rows;
    for (int i = first; i < first + size; ++i)
    {
        rows.append(QJsonObject{{"user_id", QString::number(i)},
                                {"followed_at", "2024-01-01T00:00:00Z"}});
    }
    QJsonObject pagination;
    if (!cursor.isEmpty())
        pagination.insert("cursor", cursor);
    return {{"data", rows}, {"total", total}, {"pagination", pagination}};
}

bool readPage(Transfer &t, const QJsonObject &data)
{
    if (!t.canRead())
        return false;
    const auto query = t.beginRead("77");
    return !t.canRead() && query.queryItemValue("broadcaster_id") == "77" &&
           query.queryItemValue("first") == "100" && t.consume(data);
}

TEST(FollowTransfer, ThreeHourWindowAndAdaptiveSixHundredPerMinute)
{
    EXPECT_EQ(maxDurationSeconds, 10800);
    EXPECT_EQ(pageDelayMs(800, 60), 100);
    EXPECT_EQ(60000 / pageDelayMs(-1, 0), 600);
    EXPECT_EQ(pageDelayMs(620, 60), 102);  // ceil(61000 / (620 - 20))
    EXPECT_EQ(pageDelayMs(20, 2), 3000);
    EXPECT_EQ(pageDelayMs(0, 60), 61000);
    EXPECT_EQ(pageDelayMs(0, 10801), 100);
    EXPECT_LE(minBatchMs, 3 * minPageMs);
}

TEST(FollowTransfer, ThreePagesPerPacketAndBoundedPrefetch)
{
    Transfer t;
    ASSERT_TRUE(t.open(checkpoint("scan", 0, 0)));
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_FALSE(t.canSend());
        ASSERT_TRUE(readPage(t, page(100 * i + 1, 100, 901, QString::number(i + 1))));
    }
    ASSERT_TRUE(t.canSend());
    const auto first = t.beginPacket();
    EXPECT_EQ(first.value("op").toString(), "batch2");
    EXPECT_EQ(first.value("before").toString(), "");
    EXPECT_EQ(first.value("after").toString(), "3");
    const auto rows = first.value("rows").toArray();
    ASSERT_EQ(rows.size(), 300);
    for (int i = 0; i < 300; ++i)
        EXPECT_EQ(rows.at(i).toArray(), (QJsonArray{QString::number(i + 1), 1704067200}));
    for (int i = 3; i < 9; ++i)
        ASSERT_TRUE(readPage(t, page(100 * i + 1, 100, 901, QString::number(i + 1))));
    EXPECT_FALSE(t.canRead());
    EXPECT_TRUE(t.beginPacket().isEmpty());
    ASSERT_TRUE(t.acknowledge(checkpoint("scan", 1, 300, "3")));
    const auto second = t.beginPacket();
    EXPECT_EQ(second.value("before").toString(), "3");
    EXPECT_EQ(second.value("after").toString(), "6");
    EXPECT_EQ(second.value("rows").toArray().size(), 300);
    EXPECT_TRUE(t.canRead());
}

TEST(FollowTransfer, LostPacketOrAcknowledgementRestoresOnlyCommittedCursor)
{
    Transfer t;
    const auto initial = checkpoint("scan", 4, 1200, "saved");
    ASSERT_TRUE(t.open(initial));
    auto packet = [&]() {
        for (int i = 0; i < 3; ++i)
            if (!readPage(t, page(1201 + i, 1, 1210, QString::number(i + 1))))
                return QJsonObject{};
        return t.beginPacket();
    };
    const auto sent = packet();
    ASSERT_EQ(sent.value("index").toInt(), 4);
    ASSERT_TRUE(readPage(t, page(1204, 1, 1210, "prefetched")));
    ASSERT_TRUE(t.canRead());
    EXPECT_EQ(t.beginRead("77").queryItemValue("after"), "prefetched");

    // Disconnect before commit, dropping both prefetched and in-flight reads.
    ASSERT_TRUE(t.open(initial));
    EXPECT_FALSE(t.consume(page(1205, 1, 1210, "stale")));
    EXPECT_EQ(packet(), sent);
    // A retry can get the same acknowledgement, but cannot apply it twice.
    const auto committed = checkpoint("scan", 5, 1203, "3");
    ASSERT_TRUE(t.acknowledge(committed));
    EXPECT_FALSE(t.acknowledge(committed));
    EXPECT_EQ(t.count(), 1203);

    // Disconnect after commit but before the next acknowledgement arrives.
    ASSERT_TRUE(readPage(t, page(1204, 1, 1204)));
    ASSERT_EQ(t.beginPacket().value("before").toString(), "3");
    ASSERT_TRUE(t.open(checkpoint("head", 6, 1204)));
    EXPECT_FALSE(t.canSend());
    EXPECT_FALSE(t.beginRead("77").hasQueryItem("after"));
}

TEST(FollowTransfer, TailAndHeadMayOverlapAndOnlyTargetedChecksCorrectDates)
{
    Transfer t;
    ASSERT_TRUE(t.open(checkpoint("scan", 1, 300, "tail")));
    ASSERT_TRUE(readPage(t, page(300, 2, 301)));
    ASSERT_FALSE(t.canRead());
    EXPECT_EQ(t.beginPacket().value("rows").toArray().size(), 2);
    ASSERT_TRUE(t.acknowledge(checkpoint("head", 2, 301)));
    ASSERT_TRUE(readPage(t, page(1, 100, 301, "older")));
    EXPECT_EQ(t.beginPacket().value("phase").toString(), "head");
    EXPECT_FALSE(t.canRead());
    auto verify = checkpoint("verify", 3, 301);
    verify["check"] = QJsonArray{"1", "301"};
    ASSERT_TRUE(t.acknowledge(verify));
    EXPECT_EQ(t.beginRead("77").queryItemValue("user_id"), "1");
    ASSERT_TRUE(t.consume(page(1, 1, 1)));
    EXPECT_EQ(t.beginRead("77").queryItemValue("user_id"), "301");
    ASSERT_TRUE(t.consume(page(1, 0, 0)));
    EXPECT_FALSE(t.canSend());
    const auto query = t.beginRead("77");
    EXPECT_FALSE(query.hasQueryItem("user_id"));
    EXPECT_FALSE(query.hasQueryItem("after"));
    ASSERT_TRUE(t.consume(page(1, 100, 300, "older")));
    const auto finish = t.beginPacket();
    EXPECT_EQ(finish.value("op").toString(), "finish2");
    EXPECT_EQ(finish.value("expected").toInt(), 300);
    EXPECT_EQ(finish.value("observed").toInt(), 300);
    EXPECT_EQ(finish.value("fixes").toArray(),
              (QJsonArray{QJsonArray{"1", 1704067200}, QJsonArray{"301", 0}}));
    auto done = checkpoint("done", 4, 300);
    done["observed"] = 300;
    ASSERT_TRUE(t.acknowledge(done));
    EXPECT_TRUE(t.done());
    EXPECT_FALSE(t.canSend());
    EXPECT_FALSE(t.canRead());
    ASSERT_TRUE(t.open(done));
    EXPECT_TRUE(t.done());
    EXPECT_EQ(t.total(), 300);
    EXPECT_TRUE(t.beginPacket().isEmpty());
}

TEST(FollowTransfer, ShortSnapshotRechecksHeadWithoutCarryingStaleRemovals)
{
    Transfer t;
    auto verify = checkpoint("verify", 5, 2);
    verify["check"] = QJsonArray{"2"};
    ASSERT_TRUE(t.open(verify));
    ASSERT_TRUE(readPage(t, page(1, 0, 0)));
    ASSERT_TRUE(readPage(t, page(1, 3, 3)));
    EXPECT_EQ(t.beginPacket().value("expected").toInt(), 1);
    ASSERT_TRUE(t.acknowledge(checkpoint("head", 6, 2)));
    EXPECT_FALSE(t.done());
    EXPECT_FALSE(t.canSend());
    ASSERT_TRUE(readPage(t, page(1, 3, 3)));
    const auto retry = t.beginPacket();
    EXPECT_EQ(retry.value("phase").toString(), "head");
    EXPECT_EQ(retry.value("index").toInt(), 6);
    verify = checkpoint("verify", 7, 3);
    verify["check"] = QJsonArray{};
    ASSERT_TRUE(t.acknowledge(verify));
    ASSERT_TRUE(readPage(t, page(1, 3, 3)));
    const auto finish = t.beginPacket();
    EXPECT_EQ(finish.value("fixes").toArray().size(), 0);
    EXPECT_EQ(finish.value("expected").toInt(), 3);
    auto done = checkpoint("done", 8, 3);
    done["observed"] = 3;
    ASSERT_TRUE(t.acknowledge(done));
    EXPECT_TRUE(t.done());
}

TEST(FollowTransfer, FinalPageNegotiationMergesNewFollowsAndSupportsReview)
{
    for (bool supported : {false,true})
    {
        Transfer t;
        auto verify = checkpoint("verify", 7, 1000);
        verify["check"] = QJsonArray{};
        if (supported) verify["finalPage"] = true;
        ASSERT_TRUE(t.open(verify));
        ASSERT_TRUE(readPage(t, page(1,100,1001,"end")));
        const auto packet = t.beginPacket();
        EXPECT_EQ(packet.contains("latest"),supported);
        EXPECT_EQ(packet.contains("retain"),supported);
        if (supported)
        {
            EXPECT_EQ(packet["latest"].toArray().size(),100);
            EXPECT_EQ(packet["retain"].toString(),"retain-for-recheck-v1");
        }
        auto done = checkpoint("done",8,1001);
        done["observed"] = 1001;
        EXPECT_EQ(t.acknowledge(done),supported);
    }
    Transfer review;
    auto verify = checkpoint("verify",4,1000);
    verify["check"] = QJsonArray{};
    verify["finalPage"] = true;
    ASSERT_TRUE(review.open(verify));
    ASSERT_TRUE(readPage(review,page(1,100,1002,"after")));
    review.beginPacket();
    auto state = checkpoint("review",5,1001);
    state["observed"] = 1002;
    ASSERT_TRUE(review.acknowledge(state));
    EXPECT_TRUE(review.review());
    EXPECT_FALSE(review.done());
    EXPECT_FALSE(review.canRead());
    EXPECT_FALSE(review.canSend());
    ASSERT_TRUE(review.open(verify));
    auto bad = page(1,2,1002);
    auto rows = bad["data"].toArray();
    rows[1] = rows.first().toObject();
    bad["data"] = rows;
    EXPECT_FALSE(readPage(review,bad));
}

TEST(FollowTransfer, RejectsInvalidPagesAndConflictingCheckpoints)
{
    Transfer t;
    EXPECT_FALSE(t.open(checkpoint("other", 0, 0)));
    auto verify = checkpoint("verify", 5, 2);
    verify["check"] = QJsonArray{"2", "2"};
    EXPECT_FALSE(t.open(verify));
    verify["check"] = QJsonArray{"2"};
    ASSERT_TRUE(t.open(verify));
    EXPECT_FALSE(readPage(t, page(3, 1, 1)));
    const auto scan = checkpoint("scan", 1, 300, "saved");
    for (const auto &bad : {page(1, 1, 301, "saved"), page(1, 101, 401),
                            page(0, 1, 301), page(1, 0, 301, "next"), QJsonObject{}})
    {
        ASSERT_TRUE(t.open(scan));
        EXPECT_FALSE(readPage(t, bad));
        EXPECT_FALSE(t.canSend());
    }
    ASSERT_TRUE(t.open(scan));
    ASSERT_TRUE(readPage(t, page(301, 1, 301)));
    ASSERT_FALSE(t.beginPacket().isEmpty());
    EXPECT_FALSE(t.acknowledge(checkpoint("head", 3, 301)));
    EXPECT_FALSE(t.acknowledge(checkpoint("head", 2, 302)));
    EXPECT_FALSE(t.acknowledge(checkpoint("scan", 2, 301, "wrong")));
    EXPECT_FALSE(t.acknowledge(checkpoint("done", 2, 301)));
    EXPECT_EQ(t.count(), 300);
    EXPECT_FALSE(t.done());
}

// An in-memory manager exercises the real Qt timers, replies and panel lifetime.
// No request can leave the test process.
class SnapshotReply final : public QNetworkReply
{
public:
    SnapshotReply(QObject *parent, const QNetworkRequest &req, QIODevice *outgoing)
        : QNetworkReply(parent)
    {
        setRequest(req);
        setUrl(req.url());
        open(QIODevice::ReadOnly);
        if (outgoing)
            payload = outgoing->readAll();
    }

    void reply(const QJsonObject &obj, int http = 200)
    {
        response = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, http);
        setFinished(true);
        Q_EMIT readyRead();
        Q_EMIT finished();
    }
    void abort() override
    {
        if (isFinished()) return;
        aborted = true;
        setFinished(true);
        Q_EMIT finished();
    }

    QByteArray payload;
    bool aborted = false;

private:
    QByteArray response;
    qint64 readData(char *data, qint64 size) override
    {
        if (response.isEmpty()) return -1;
        const auto n = std::min<qint64>(response.size(), size);
        std::memcpy(data, response.constData(), static_cast<size_t>(n));
        response.remove(0, n);
        return n;
    }
};

class SnapshotNetwork final : public QNetworkAccessManager
{
public:
    QList<QPointer<SnapshotReply>> requests;
    QNetworkReply *createRequest(Operation, const QNetworkRequest &req, QIODevice *data) override
    {
        auto *reply = new SnapshotReply(this, req, data);
        requests.append(reply);
        return reply;
    }
    SnapshotReply *next(int index)
    {
        QElapsedTimer clock;
        clock.start();
        while (requests.size() <= index && clock.elapsed() < 3000)
        {
            QCoreApplication::processEvents();
            QThread::msleep(2);
        }
        return requests.value(index);
    }
};

const auto permission = QJsonObject{{"user_id", "55"}, {"client_id", "client"},
    {"scopes", QJsonArray{"moderator:read:followers"}}};

struct SnapshotFixture {
    mock::BaseApplication app;
    bool allowed = true;
    Source source{"77", "55", "client", [this](bool) { return allowed; },
                  [] { return QStringLiteral("test-only"); }};
    SnapshotNetwork *net = new SnapshotNetwork;
    Session job{nullptr, std::unique_ptr<QNetworkAccessManager>(net), [] {
        return noctis::PublicServerCredential{"device", "fake", "55", 1};
    }};
    const QString code = QString(32, 'a');
    QWidget root;

    Dialog *open()
    {
        auto *panel = new Dialog(&root, "fixture_room", source, job);
        panel->show();
        QCoreApplication::processEvents();
        return panel;
    }
};

TEST(FollowTransfer, PanelReportsSavedReviewWithoutCallingItComplete)
{
    SnapshotFixture f;
    QPointer<Dialog> dialog = f.open();
    ASSERT_TRUE(f.job.begin(f.source,f.code,true));
    ASSERT_NE(f.net->next(0),nullptr);
    f.net->next(0)->reply(permission);
    ASSERT_NE(f.net->next(1),nullptr);
    auto verify = checkpoint("verify",87,1000);
    verify["check"] = QJsonArray{};
    verify["finalPage"] = true;
    f.net->next(1)->reply(verify);
    ASSERT_NE(f.net->next(2),nullptr);
    f.net->next(2)->reply(page(1,100,1002,"more"));
    ASSERT_NE(f.net->next(3),nullptr);
    const auto packet = QJsonDocument::fromJson(f.net->next(3)->payload).object();
    EXPECT_EQ(packet["latest"].toArray().size(),100);
    EXPECT_EQ(packet["expected"].toInt(),1000);
    EXPECT_EQ(packet["observed"].toInt(),1002);
    auto saved = checkpoint("review",88,1001);
    saved["observed"] = 1002;
    f.net->next(3)->reply(saved);
    QCoreApplication::processEvents();
    ASSERT_FALSE(f.job.running());
    const auto *label = dialog->findChild<QLabel *>("SnapshotProgress");
    ASSERT_TRUE(label && label->isVisible());
    EXPECT_TRUE(label->text().contains("1001") && label->text().contains("1002"));
    EXPECT_FALSE(dialog->findChild<QCheckBox *>()->isChecked());
    if (const auto path = qEnvironmentVariable("NOCTIS_FOLLOW_FIXTURE"); !path.isEmpty())
        EXPECT_TRUE(dialog->grab().save(path + ".review.png"));
}

TEST(FollowTransfer, PanelCanCloseDuringUploadAndReattachBeforeOrAfterCompletion)
{
    SnapshotFixture f;
    QPointer<Dialog> dialog = f.open();
    auto *input = dialog->findChild<QLineEdit *>();
    auto *consent = dialog->findChild<QCheckBox *>();
    auto *start = dialog->findChild<QPushButton *>("SnapshotStart");
    ASSERT_TRUE(input && consent && start);
    input->setText(f.code);
    start->click();
    ASSERT_FALSE(f.job.running());
    consent->setChecked(true);
    start->click();
    ASSERT_TRUE(f.job.activeFor("77", "55"));
    ASSERT_NE(f.net->next(0), nullptr);
    f.net->next(0)->reply(permission);
    ASSERT_NE(f.net->next(1), nullptr);
    f.net->next(1)->reply(checkpoint("scan", 0, 0));
    ASSERT_NE(f.net->next(2), nullptr);
    f.net->next(2)->reply(page(1, 21, 21));
    auto *batch = f.net->next(3);
    ASSERT_NE(batch, nullptr);
    ASSERT_EQ(QJsonDocument::fromJson(batch->payload).object()["op"].toString(), "batch2");
    auto *close = dialog->findChild<QToolButton *>("DialogClose");
    ASSERT_NE(close, nullptr);
    close->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_TRUE(dialog.isNull());
    ASSERT_TRUE(f.job.running());
    ASSERT_FALSE(batch->aborted);
    batch->reply(checkpoint("head", 1, 21));
    ASSERT_NE(f.net->next(4), nullptr);
    dialog = f.open();
    auto *progress = dialog->findChild<QLabel *>("SnapshotProgress");
    ASSERT_NE(progress, nullptr);
    EXPECT_TRUE(progress->text().contains("21"));
    EXPECT_FALSE(dialog->findChild<QLineEdit *>()->isVisible());
    EXPECT_FALSE(f.job.begin(f.source, f.code, true));
    EXPECT_EQ(f.net->requests.size(), 5);
    EXPECT_TRUE(f.job.activeFor("77", "55"));
    EXPECT_FALSE(f.job.activeFor("78", "55"));
    EXPECT_FALSE(f.job.activeFor("77", "56"));
    auto other = f.source;
    other.room = "78";
    EXPECT_FALSE(f.job.statusFor(other).contains("21"));
    f.job.pause(other);
    EXPECT_TRUE(f.job.running());
    if (const auto path = qEnvironmentVariable("NOCTIS_FOLLOW_FIXTURE"); !path.isEmpty())
        EXPECT_TRUE(dialog->grab().save(path));
    dialog->reject();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_TRUE(dialog.isNull());
    f.net->next(4)->reply(page(1, 21, 21));
    ASSERT_NE(f.net->next(5), nullptr);
    auto verify = checkpoint("verify", 2, 21);
    verify["check"] = QJsonArray{};
    f.net->next(5)->reply(verify);
    ASSERT_NE(f.net->next(6), nullptr);
    f.net->next(6)->reply(page(1, 21, 21));
    ASSERT_NE(f.net->next(7), nullptr);
    auto done = checkpoint("done", 3, 21);
    done["observed"] = 21;
    f.net->next(7)->reply(done);
    EXPECT_FALSE(f.job.running());
    dialog = f.open();
    EXPECT_EQ(f.net->requests.size(), 8);
    EXPECT_TRUE(dialog->findChild<QLabel *>("SnapshotProgress")->text().contains("21"));
    EXPECT_TRUE(f.job.statusFor(other).isEmpty());
}

TEST(FollowTransfer, BackgroundRetryKeepsPayloadAndPauseCancelsInFlightWork)
{
    SnapshotFixture f;
    ASSERT_TRUE(f.job.begin(f.source, f.code, true));
    ASSERT_NE(f.net->next(0), nullptr);
    f.net->next(0)->reply(permission);
    ASSERT_NE(f.net->next(1), nullptr);
    const auto body = f.net->next(1)->payload;
    f.net->next(1)->reply({}, 503);
    auto *retry = f.net->next(2);
    ASSERT_NE(retry, nullptr);
    EXPECT_EQ(retry->payload, body);
    auto *panel = f.open();
    auto *pause = panel->findChild<QPushButton *>("SnapshotStart");
    ASSERT_NE(pause, nullptr);
    pause->click();
    EXPECT_FALSE(f.job.running());
    EXPECT_TRUE(retry->aborted);
    EXPECT_FALSE(panel->findChild<QCheckBox *>()->isChecked());
    EXPECT_FALSE(f.job.begin(f.source, f.code, false));
    ASSERT_TRUE(f.job.begin(f.source, f.code, true));
    ASSERT_NE(f.net->next(3), nullptr);
    f.net->next(3)->reply(permission);
    ASSERT_NE(f.net->next(4), nullptr);
    f.net->next(4)->reply(checkpoint("scan", 1, 300, "confirmed"));
    ASSERT_NE(f.net->next(5), nullptr);
    EXPECT_EQ(QUrlQuery(f.net->next(5)->url()).queryItemValue("after"), "confirmed");
    f.allowed = false;
    f.net->next(5)->reply(page(301, 1, 301));
    EXPECT_FALSE(f.job.running());
    EXPECT_EQ(f.net->requests.size(), 6);
}

TEST(FollowTransfer, ReopeningShowsCommittedCountAndDoesNotRestartScan)
{
    const auto language = activeUiLanguage();
    const auto output = qEnvironmentVariable("NOCTIS_FOLLOW_FIXTURE");
    if (!output.isEmpty()) initializeUiLanguage("ru");
    const auto restoreLanguage = qScopeGuard([&] {
        if (!output.isEmpty()) initializeUiLanguage(language);
    });
    SnapshotFixture f;
    QPointer<Dialog> original = f.open();
    ASSERT_TRUE(f.job.begin(f.source, f.code, true));
    original->close();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_TRUE(original.isNull());
    ASSERT_NE(f.net->next(0), nullptr);
    f.net->next(0)->reply(permission);
    ASSERT_NE(f.net->next(1), nullptr);
    f.net->next(1)->reply(checkpoint("scan", 1, 300, "a"));
    for (int i = 0; i < 3; ++i)
    {
        auto *r = f.net->next(2 + i);
        ASSERT_NE(r, nullptr);
        r->reply(page(301 + 100*i, 100, 900, QString::number(i+1)));
    }
    auto *batch = f.net->next(5);
    ASSERT_NE(batch, nullptr);
    ASSERT_FALSE(batch->payload.isEmpty());
    auto *panel = f.open();
    auto *bar = panel->findChild<QProgressBar *>();
    ASSERT_NE(bar, nullptr);
    ASSERT_TRUE(bar->isVisible());
    EXPECT_EQ(bar->maximum(), 900);
    EXPECT_EQ(bar->value(), 300);
    batch->reply(checkpoint("scan", 2, 600, "3"));
    EXPECT_EQ(bar->value(), 600);
    if (!output.isEmpty()) EXPECT_TRUE(panel->grab().save(output + ".progress.png"));
    panel->findChild<QPushButton *>("SnapshotStart")->click();
    EXPECT_FALSE(f.job.running());
    EXPECT_FALSE(bar->isVisible());
    EXPECT_TRUE(panel->findChild<QLineEdit *>()->isVisible());
    EXPECT_TRUE(panel->findChild<QLabel *>("SnapshotProgress")->text().contains("600"));
    if (!output.isEmpty()) EXPECT_TRUE(panel->grab().save(output + ".paused.png"));
}

TEST(FollowTransfer, BackgroundGuardCancelsOnLostAccessEvenWhileWaiting)
{
    SnapshotFixture f;
    ASSERT_TRUE(f.job.begin(f.source, f.code, true));
    ASSERT_NE(f.net->next(0), nullptr);
    QPointer<SnapshotReply> pending = f.net->next(0);
    f.allowed = false;
    QElapsedTimer clock;
    clock.start();
    while (f.job.running() && clock.elapsed() < 2500)
    {
        QCoreApplication::processEvents();
        QThread::msleep(2);
    }
    EXPECT_FALSE(f.job.running());
    EXPECT_TRUE(!pending || pending->aborted);
    EXPECT_FALSE(f.job.begin(f.source, f.code, true));
    EXPECT_EQ(f.net->requests.size(), 1);
}

}  // namespace
}  // namespace chatterino::snapshot
