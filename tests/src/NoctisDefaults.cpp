#include "mocks/BaseApplication.hpp"
#include "common/network/PublicServerIntro.hpp"
#include "Test.hpp"
#include <QFile>
#include <QTemporaryDir>

using namespace chatterino;

TEST(NoctisDefaults, ServerIntroSkipsExistingApplicantsWithoutReadingKeys)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto has = [&](const QStringList &ids) {
        return noctis::hasPublicServerRequestState(dir.path(), ids);
    };
    EXPECT_FALSE(has({"42"}));
    QFile file(dir.filePath("noctis-relay-42.dpapi"));
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    EXPECT_FALSE(has({"42"}));
    ASSERT_GT(file.write("synthetic-not-a-key"), 0);
    file.close();
    EXPECT_TRUE(has({"42"}));
    EXPECT_TRUE(has({"43", "42"}));
    EXPECT_FALSE(has({"43"}));
    EXPECT_FALSE(has({}));
    EXPECT_FALSE(has({"../../42"}));
}

TEST(NoctisDefaults, ExistingProfileForcesEmbeddedThemeAndIrcOnce)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto path=dir.filePath("custom.json");
    ASSERT_TRUE(QFile::copy(":/themes/Noctis-Dark.json",path));
    mock::BaseApplication app(QStringLiteral(R"({"appearance":{"theme":{"name":"custom.json"},"uiScale2":1.25},"misc":{"noctisThemeMigrated":true,"chatSendProtocol":"Helix"}})"),true,path);
    app.settings.disableSave();
    EXPECT_EQ(app.theme.themeName.getValue(),"Noctis-Dark");
    EXPECT_EQ(app.settings.chatSendProtocol.getEnum(),ChatSendProtocol::IRC);
    EXPECT_FALSE(app.settings.shouldSendHelixChat());
    EXPECT_TRUE(QFile::exists(path));
}
TEST(NoctisDefaults, LaterIntentionalChoicesAreNotReset)
{
    mock::BaseApplication app(QStringLiteral(R"({"appearance":{"theme":{"name":"Light"}},"misc":{"noctisThemeIrcDefaultsApplied":true,"noctisThemeMigrated":true,"chatSendProtocol":"Helix"}})"),true);
    app.settings.disableSave();
    EXPECT_EQ(app.theme.themeName.getValue(),"Light");
    EXPECT_EQ(app.settings.chatSendProtocol.getEnum(),ChatSendProtocol::Helix);
    EXPECT_TRUE(app.settings.shouldSendHelixChat());
    app.settings.chatSendProtocol=QStringLiteral("Default");
    EXPECT_FALSE(app.settings.shouldSendHelixChat());
}
TEST(NoctisDefaults, NewProfileUsesIrcAndNoctisTheme)
{
    mock::BaseApplication app(true);
    app.settings.disableSave();
    EXPECT_EQ(app.theme.themeName.getValue(),"Noctis-Dark");
    EXPECT_EQ(app.settings.chatSendProtocol.getEnum(),ChatSendProtocol::IRC);
}

TEST(NoctisDefaults, UnlistedSevenTvEmotesAreEnabledByDefault)
{
    mock::BaseApplication app;
    app.settings.disableSave();
    EXPECT_TRUE(app.settings.showUnlistedSevenTVEmotes.getValue());
}

TEST(NoctisDefaults, ExistingProfileEnablesUnlistedSevenTvEmotes)
{
    mock::BaseApplication app(
        QStringLiteral(R"({"emotes":{"showUnlistedSevenTVEmotes":false}})"),
        true);
    app.settings.disableSave();
    EXPECT_TRUE(app.settings.showUnlistedSevenTVEmotes.getValue());
}

TEST(NoctisDefaults, UnlistedSevenTvOptOutSurvivesAfterMigration)
{
    mock::BaseApplication app(
        QStringLiteral(
            R"({"emotes":{"showUnlistedSevenTVEmotes":false,"showUnlistedEmotes":true},"misc":{"noctisUnlistedSevenTVDefaultApplied":true}})"),
        true);
    app.settings.disableSave();
    EXPECT_FALSE(app.settings.showUnlistedSevenTVEmotes.getValue());
}
