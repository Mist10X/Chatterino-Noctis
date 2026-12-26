#include "mocks/BaseApplication.hpp"
#include "common/network/PublicServerIntro.hpp"
#include "Test.hpp"
#include "widgets/dialogs/font/FontFamilyWidget.hpp"
#include "widgets/helper/UsercardChrome.hpp"
#include <QFile>
#include <QFontDatabase>
#include <QLineEdit>
#include <QTemporaryDir>

using namespace chatterino;

TEST(NoctisDefaults, BundledFontAvailableWithSavedAlternative)
{
    mock::BaseApplication app(QStringLiteral(
        R"({"appearance":{"currentFontFamily":"Arial","currentFontSize":14,"currentFontWeight":400},"misc":{"noctisFontDefaultsApplied":true,"noctisThemeIrcDefaultsApplied":true}})"), true);
    app.settings.disableSave();
    const auto bundled = QStringLiteral("Noctis Montserrat");
    ASSERT_TRUE(QFontDatabase::families().contains(bundled));
    FontFamilyWidget picker(QFont(app.settings.chatFontFamily.getValue()));
    auto *list = picker.findChild<QListView *>();
    auto *search = picker.findChild<QLineEdit *>();
    ASSERT_NE(list, nullptr);
    ASSERT_NE(search, nullptr);
    auto *model = list->model();
    ASSERT_GT(model->rowCount(), 0);
    EXPECT_EQ(model->index(0, 0).data().toString(), bundled);
    search->setText(bundled);
    // Windows can expose an additional "Noctis Montserrat SemiBold".
    ASSERT_EQ(model->match(model->index(0, 0), Qt::DisplayRole, bundled,
                           -1, Qt::MatchExactly).size(), 1);
    list->setCurrentIndex(model->index(0, 0));
    EXPECT_EQ(picker.getSelected(), bundled);
    EXPECT_EQ(app.settings.chatFontFamily.getValue(), QStringLiteral("Arial"));
    EXPECT_EQ(app.settings.chatFontSize.getValue(), 14);
    EXPECT_EQ(app.settings.chatFontWeight.getValue(), 400);
}

TEST(NoctisDefaults, EmbeddedThemeAndSurfacesReturnAfterSwitch)
{
    mock::BaseApplication app(QStringLiteral(
        R"({"appearance":{"theme":{"name":"Light"}},"misc":{"noctisThemeIrcDefaultsApplied":true}})"), true);
    app.settings.disableSave();
    const auto original = app.theme.availableThemes();
    ASSERT_FALSE(original.empty());
    EXPECT_EQ(original.front().second.toString(), QStringLiteral("Noctis-Dark"));
    EXPECT_TRUE(app.theme.isLightTheme());
    for (const auto &key : {"Light", "Dark", "White", "Tokyo-Night"})
    {
        app.theme.themeName = QString::fromLatin1(key);
        const auto colors = usercardChrome::palette(app.theme.isLightTheme());
        EXPECT_EQ(QColor(colors.messages), app.theme.messages.backgrounds.regular);
        EXPECT_EQ(QColor(colors.accent), app.theme.palette.color(QPalette::Link));
        EXPECT_GE(surfaces::contrast(QColor(colors.panel), QColor(colors.foreground)), 4.5);
        EXPECT_GE(surfaces::contrast(QColor(colors.cover), QColor(colors.foreground)), 4.5);
        EXPECT_GE(surfaces::contrast(QColor(colors.messages), QColor(colors.accent)), 4.5);
        EXPECT_EQ(app.theme.availableThemes(), original);
    }
    app.theme.themeName = original.front().second.toString();
    EXPECT_FALSE(surfaces::custom.has_value());
    EXPECT_EQ(usercardChrome::palette(false).profile, QStringLiteral("#1a1b23"));
    EXPECT_EQ(app.theme.availableThemes(), original);
}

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
