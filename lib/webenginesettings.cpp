/****************************************************************************
**
** Copyright (C) 2021 Jolla Ltd.
** Copyright (c) 2021 Open Mobile Platform LLC
**
****************************************************************************/

/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "webengine.h"
#include "webenginesettings.h"
#include "webenginesettings_p.h"

#include <qmozenginesettings.h>

#include <silicatheme.h>

#include <QtCore/QFile>
#include <QtCore/QLocale>
#include <QtCore/QSettings>
#include <QtCore/QSize>
#include <QtCore/QStandardPaths>
#include <QtCore/QtMath>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>
#include <QtGui/QStyleHints>
#include <QtGui/QColor>
#include <QtCore/QTimer>
#include <sys/sysinfo.h>

#include "logging.h"

Q_GLOBAL_STATIC(SailfishOS::WebEngineSettings, webEngineSettingsInstance)
Q_GLOBAL_STATIC(SailfishOS::WebEngineSettingsPrivate, webEngineSettingsPrivateInstance)

#define SAILFISH_WEBENGINE_DEFAULT_PIXEL_RATIO 1.5

/*!
    \class SailfishOS::WebEngineSettings
    \brief Provides access to the global web engine settings.
    \inmodule SailfishWebView
    \inherits QMozEngineSettings

    Singleton class which provides access to the global Web engine settings.
*/

static bool testScreenDimensions(qreal pixelRatio)
{
    QScreen *screen = QGuiApplication::primaryScreen();
    qreal w = screen->size().width() / pixelRatio;
    qreal h = screen->size().height() / pixelRatio;
    return fmod(w, 1.0) == 0 && fmod(h, 1.0) == 0;
}

static quint64 getTotalMemory()
{
    struct sysinfo info;
    sysinfo(&info);
    return info.totalram;
}

static const QSettings &quickSettings()
{
    static const QSettings settings(QSettings::SystemScope, QStringLiteral("QtProject"), QStringLiteral("QtQuick2"));
    return settings;
}

static int getPressAndHoldDelay()
{
    return quickSettings().value(QStringLiteral("QuickMouseArea/PressAndHoldDelay"), 800).toInt();
}

static const int PressAndHoldDelay(getPressAndHoldDelay());

SailfishOS::WebEngineSettingsPrivate *SailfishOS::WebEngineSettingsPrivate::instance()
{
    return webEngineSettingsPrivateInstance();
}

SailfishOS::WebEngineSettingsPrivate::WebEngineSettingsPrivate(QObject *parent)
    : QObject(parent)
{
}

SailfishOS::WebEngineSettingsPrivate::~WebEngineSettingsPrivate()
{
}

/*!
    \brief Initialises the WebEngineSettings class.

    The \c initialize method sets up default gecko preferences needed in order
    for the WebView to work correctly.

    If you need to set specific settings which differ from the default, it's
    recommended that you do so after this initialisation has been called, to
    avoid your settings being overwritten by it.

    This will be called automatically during QML initialisation, but it can
    also be called manually in your code in order to control the order of
    initialisation. Calling this method after intialialisation has already
    been performed has no effect.

    Hence the following is safe:

    \code
        SailfishOS::WebEngine::instance() *engineSettings = SailfishOS::WebEngineSettings::instance();
        engineSettings->initialize();
        engineSettings->setPreference(QStringLiteral("ui.textSelectBackground"), QLatin1String("#55ff55"));
    \endcode
*/
void SailfishOS::WebEngineSettings::initialize()
{
    static bool isInitialized = false;
    if (isInitialized) {
        return;
    }

    SailfishOS::WebEngineSettings *engineSettings = instance();

    // Infer and set Accept-Language header from the current system locale
    QString langs;
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    QStringList locale = QLocale::system().name().split("_", Qt::SkipEmptyParts);
#else
    QStringList locale = QLocale::system().name().split("_", QString::SkipEmptyParts);
#endif
    if (locale.size() > 1) {
        langs = QString("%1-%2,%3").arg(locale.at(0)).arg(locale.at(1)).arg(locale.at(0));
    } else {
        langs = locale.at(0);
    }
    engineSettings->setPreference(QStringLiteral("intl.accept_languages"),
                                  QVariant::fromValue<QString>(langs));

    Silica::Theme *silicaTheme = Silica::Theme::instance();

    // Notify gecko when the ambience switches between light and dark
    if (engineSettings->isInitialized()) {
        engineSettings->d->notifyColorSchemeChanged();
    } else {
        connect(engineSettings, &SailfishOS::WebEngineSettings::initialized,
                engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::notifyColorSchemeChanged);
    }
    connect(silicaTheme, &Silica::Theme::colorSchemeChanged,
            engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::queueThemeUpdate);
    connect(silicaTheme, &Silica::Theme::highlightColorChanged,
            engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::queueThemeUpdate);
    connect(silicaTheme, &Silica::Theme::highlightBackgroundColorChanged,
            engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::queueThemeUpdate);
    connect(silicaTheme, &Silica::Theme::primaryColorChanged,
            engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::queueThemeUpdate);
    connect(silicaTheme, &Silica::Theme::secondaryColorChanged,
            engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::queueThemeUpdate);
    connect(silicaTheme, &Silica::Theme::overlayBackgroundColorChanged,
            engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::queueThemeUpdate);
    connect(silicaTheme, &Silica::Theme::secondaryHighlightColorChanged,
            engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::queueThemeUpdate);

    // Subscribe to gecko messages
    // When the embedliteviewcreated notification is received the ambience notification will be sent again
    SailfishOS::WebEngine *webEngine = SailfishOS::WebEngine::instance();
    connect(webEngine, &SailfishOS::WebEngine::recvObserve,
            engineSettings->d, &SailfishOS::WebEngineSettingsPrivate::oneShotNotifyColorSchemeChanged);
    webEngine->addObserver(QStringLiteral("embedliteviewcreated"));

    isInitialized = true;

    qreal pixelRatio = SAILFISH_WEBENGINE_DEFAULT_PIXEL_RATIO * silicaTheme->pixelRatio();
    // Round to nearest even rounding factor
    pixelRatio = qRound(pixelRatio / 0.5) * 0.5;

    int screenWidth = QGuiApplication::primaryScreen()->size().width();

    // Do not floor the pixel ratio if the pixel ratio less than 2.0 (1.5 is minimum).
    if (pixelRatio >= 2.0 && !testScreenDimensions(pixelRatio)) {
        qreal tempPixelRatio = qFloor(pixelRatio);
        if (testScreenDimensions(tempPixelRatio)) {
            pixelRatio = tempPixelRatio;
        }
    } else if (screenWidth >= 1080) {
        pixelRatio = qRound(pixelRatio);
    }

    engineSettings->setPixelRatio(pixelRatio);

    // Guard preferences that should be written only once. If a preference needs to be
    // forcefully written upon each start that should happen before this.
    QString appConfig = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QFile markerFile(QString("%1/__PREFS_WRITTEN__").arg(appConfig));
    if (markerFile.exists()) {
        return;
    }

    engineSettings->setPreference(QStringLiteral("apz.fling_stopped_threshold"), QLatin1String("0.13"));

    // Theme settings.
    engineSettings->setPreference(QStringLiteral("ui.textSelectBackground"), QLatin1String("#878787"));

    // Make long press timeout equal to the one in Qt
    engineSettings->setPreference(QStringLiteral("ui.click_hold_context_menus.delay"), QVariant(PressAndHoldDelay));

    // Disable wasm_baselinejit to avoid crashes on lower memory devices; see JB#56635
    quint64 totalMemory = getTotalMemory();
    if (totalMemory < (2.5 * 1024 * 1024 * 1024)) {
        // Devices with roughly 2Gb and lower
        qCInfo(lcWebengineLog) << "Lower memory: disabling wasm_baselinejit";
        engineSettings->setPreference(QStringLiteral("javascript.options.wasm_baselinejit"), false);
    }

    engineSettings->setPreference(QStringLiteral("browser.enable_automatic_image_resizing"),
                                  QVariant::fromValue<bool>(true));

    // Enable user agent overrides
    engineSettings->setPreference(QStringLiteral("general.useragent.updates.enabled"),
                                  QVariant::fromValue<bool>(true));

    markerFile.open(QIODevice::ReadWrite | QIODevice::Truncate);
    markerFile.close();
}

/*!
    \internal
    \brief Notifies gecko about ambience color scheme changes.
*/
void SailfishOS::WebEngineSettingsPrivate::notifyColorSchemeChanged()
{
    sendTheme(false);
}

static qreal relativeLuminance(const QColor &color)
{
    const auto linear = [](qreal value) {
        return value <= 0.04045 ? value / 12.92 : qPow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
            + 0.0722 * linear(color.blueF());
}

static QColor contrastingText(const QColor &background)
{
    return relativeLuminance(background) > 0.179 ? QColor(Qt::black) : QColor(Qt::white);
}

static QColor blendColor(const QColor &color, const QColor &background, qreal opacity)
{
    return QColor(qRound(color.red() * opacity + background.red() * (1 - opacity)),
                  qRound(color.green() * opacity + background.green() * (1 - opacity)),
                  qRound(color.blue() * opacity + background.blue() * (1 - opacity)));
}

static qreal contrastRatio(const QColor &foreground, const QColor &background)
{
    const qreal first = relativeLuminance(foreground) + 0.05;
    const qreal second = relativeLuminance(background) + 0.05;
    return qMax(first, second) / qMin(first, second);
}

static QColor readableColor(QColor color, const QColor &background, qreal minimum)
{
    color = blendColor(color, background, color.alphaF());
    const QColor foreground = contrastingText(background);
    for (int step = 0; step < 100; ++step) {
        const QColor candidate = blendColor(color, foreground, 1 - step / 100.0);
        if (contrastRatio(candidate, background) >= minimum) {
            return candidate;
        }
    }
    return foreground;
}

static QString colorName(const QColor &color)
{
    return color.name(QColor::HexRgb);
}

QVariantMap SailfishOS::WebEngineSettingsPrivate::paletteFor(bool dark) const
{
    Silica::Theme *theme = Silica::Theme::instance();
    const Silica::Theme::ColorScheme scheme = dark
            ? Silica::Theme::LightOnDark : Silica::Theme::DarkOnLight;
    const bool currentDark = theme->colorScheme() == Silica::Theme::LightOnDark;
    const QColor base = dark ? QColor(Qt::black) : QColor(Qt::white);
    QColor canvas = base;
    if (dark == currentDark) {
        canvas = theme->overlayBackgroundColor();
        if (!canvas.isValid()) {
            canvas = base;
        }
        canvas = blendColor(canvas, base, canvas.alphaF());
    }
    if ((dark && relativeLuminance(canvas) > 0.179)
            || (!dark && relativeLuminance(canvas) <= 0.179)) {
        canvas = base;
    }
    const QColor text = readableColor(dark == currentDark
            ? theme->primaryColor()
            : (dark ? theme->lightPrimaryColor() : theme->darkPrimaryColor()), canvas, 4.5);
    const QColor disabled = readableColor(dark == currentDark
            ? theme->secondaryColor()
            : (dark ? theme->lightSecondaryColor() : theme->darkSecondaryColor()), canvas, 3.0);
    const QColor reference = theme->highlightColor();
    const QColor accent = dark == currentDark ? reference
            : Silica::Theme::highlightFromColor(reference, scheme);
    const QColor secondary = dark == currentDark ? theme->secondaryHighlightColor()
            : Silica::Theme::secondaryHighlightFromColor(reference, scheme);
    const QColor highlight = dark == currentDark ? theme->highlightBackgroundColor()
            : Silica::Theme::highlightBackgroundFromColor(reference, scheme);
    const QColor opaqueAccent = blendColor(accent, canvas, accent.alphaF());
    const QColor mark = blendColor(highlight, canvas, highlight.alphaF());

    QVariantMap colors;
    colors.insert(QStringLiteral("canvas"), colorName(canvas));
    colors.insert(QStringLiteral("text"), colorName(text));
    colors.insert(QStringLiteral("disabled"), colorName(disabled));
    colors.insert(QStringLiteral("surface"), colorName(canvas));
    colors.insert(QStringLiteral("border"), colorName(disabled));
    colors.insert(QStringLiteral("accent"), colorName(opaqueAccent));
    colors.insert(QStringLiteral("accentText"), colorName(contrastingText(opaqueAccent)));
    colors.insert(QStringLiteral("link"), colorName(readableColor(accent, canvas, 4.5)));
    colors.insert(QStringLiteral("visited"), colorName(readableColor(secondary, canvas, 4.5)));
    colors.insert(QStringLiteral("active"), colorName(readableColor(highlight, canvas, 4.5)));
    colors.insert(QStringLiteral("mark"), colorName(mark));
    colors.insert(QStringLiteral("markText"), colorName(contrastingText(mark)));
    return colors;
}

void SailfishOS::WebEngineSettingsPrivate::sendTheme(bool forcePalette)
{
    if (!SailfishOS::WebEngineSettings::instance()->isInitialized()) {
        return;
    }
    QVariantMap palette;
    palette.insert(QStringLiteral("light"), paletteFor(false));
    palette.insert(QStringLiteral("dark"), paletteFor(true));
    if (forcePalette || palette != lastPalette) {
        SailfishOS::WebEngine::instance()->notifyObservers(
                QStringLiteral("ambience-colors-changed"), palette);
        lastPalette = palette;
    }
    Silica::Theme *silicaTheme = Silica::Theme::instance();
    QString scheme = silicaTheme->colorScheme() == Silica::Theme::LightOnDark
            ? QStringLiteral("dark")
            : QStringLiteral("light");
    SailfishOS::WebEngine::instance()->notifyObservers(QStringLiteral("ambience-theme-changed"), scheme);
}

void SailfishOS::WebEngineSettingsPrivate::queueThemeUpdate()
{
    if (themeUpdatePending || !SailfishOS::WebEngineSettings::instance()->isInitialized()) {
        return;
    }
    themeUpdatePending = true;
    QTimer::singleShot(0, this, &SailfishOS::WebEngineSettingsPrivate::flushThemeUpdate);
}

void SailfishOS::WebEngineSettingsPrivate::flushThemeUpdate()
{
    themeUpdatePending = false;
    notifyColorSchemeChanged();
}

/*!
    \internal
    \brief Notifies gecko about ambience color scheme change and removes observer.
*/
void SailfishOS::WebEngineSettingsPrivate::oneShotNotifyColorSchemeChanged(const QString &message, const QVariant &data)
{
    Q_UNUSED(data);
    if (message == QLatin1String("embedliteviewcreated")) {
        SailfishOS::WebEngine *webEngine = SailfishOS::WebEngine::instance();
        // Remove the observer and disconnect the signal
        webEngine->removeObserver(QStringLiteral("embedliteviewcreated"));
        disconnect(webEngine, &SailfishOS::WebEngine::recvObserve,
                   this, &SailfishOS::WebEngineSettingsPrivate::oneShotNotifyColorSchemeChanged);

        // Notify about the ambience state
        sendTheme(true);
    }
}

/*!
    \brief Returns the instance of the singleton WebEngineSettings class.

    The returned instance may not be intialised.

    \sa initialize
*/
SailfishOS::WebEngineSettings *SailfishOS::WebEngineSettings::instance()
{
    return webEngineSettingsInstance();
}

/*!
    \internal
    \brief Constructs a new WebEngineSettings instance, with the specified QObject \a parent.

    In general there should be no need to use the constructor. Call \l instance
    to return the singleton instance instead.

    \sa instance
*/
SailfishOS::WebEngineSettings::WebEngineSettings(QObject *parent)
    : QMozEngineSettings(parent)
    , d(WebEngineSettingsPrivate::instance())
{
}

/*!
    \internal
    \brief Destroys the WebEngineSettings instance.

    WebEngineSettings is a singleton, so should never be deleted.
*/
SailfishOS::WebEngineSettings::~WebEngineSettings()
{
}
