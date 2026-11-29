/*****************************************************************************
** QblueMSX - Qt6 frontend for blueMSX+
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef QBLUEMSX_APP_H
#define QBLUEMSX_APP_H

extern "C" {
#include "Platform.h"
#include "Properties.h"
}

#include <QFont>
#include <QIcon>
#include <QImage>
#include <QPalette>
#include <QMainWindow>
#include <QLabel>
#include <QToolBar>
#include <QToolButton>
#include <QOpenGLFunctions>
#include <QOpenGLWidget>
#include <functional>
#include <vector>

class QKeyEvent;
class QOpenGLShaderProgram;
class QOpenGLFramebufferObject;
class QMenu;
class QMenuBar;
class QTimer;
struct ThemePage;
struct ThemeCollection;

namespace qbm {

#define QBM_RENDER_ZOOM 2
#define QBM_TEX_WIDTH   (PLATFORM_SCREEN_WIDTH * QBM_RENDER_ZOOM)
#define QBM_TEX_HEIGHT  (PLATFORM_SCREEN_HEIGHT * QBM_RENDER_ZOOM)

/* Runs `fn` on the UI thread once control is back in the event loop. Safe
** from any thread. */
void post(std::function<void()> fn);

int hidFromKeyEvent(const QKeyEvent* e);

/* ---- The emulated screen --------------------------------------------------- */

class ScreenWidget : public QOpenGLWidget, protected QOpenGLFunctions {
    Q_OBJECT
public:
    explicit ScreenWidget(QWidget* parent = nullptr);

    /* Renders the latest frame (UI thread, on the core's request). */
    void uploadFrame();
    void setMouseCaptured(bool on);
    void showNotice(const QString& text);
    QRect screenRect() const { return screenArea; }

protected:
    void initializeGL() override;
    void paintGL() override;
    void keyPressEvent(QKeyEvent* e) override;
    void keyReleaseEvent(QKeyEvent* e) override;
    void focusInEvent(QFocusEvent* e) override;
    void focusOutEvent(QFocusEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    bool focusNextPrevChild(bool) override { return false; }   /* Tab is an MSX key */

private:
    /* QtScreenGL.cpp: the frame drawn by a shader (sharp scaling, scanlines
    ** at the output resolution); QPainter when that is not available. */
    bool drawWithShader();
    void drawWithPainter();
    void uploadTexture();
    void drawPicture();
    void recordShaderFrame();
    void shadeForRecording();
    void uploadImage(const QImage& image);
public:
    void shadeReplayFrames();
private:

    QImage frame;
    bool   frameDirty = true;
    bool   presentOwed = false;     /* uploaded, not yet swapped: vblank sync waits */
    QOpenGLShaderProgram* program = nullptr;
    unsigned texture = 0;
    QOpenGLFramebufferObject* recordTarget = nullptr;
    std::vector<unsigned char> recordPixels;
    QRect  screenArea;
    QPoint lastMouse;
    bool   captured = false;
    QLabel* notice;
    QTimer* noticeTimer;
};

/* ---- Toolbar and status bar of the Qt window (QtChrome.cpp) ---------------------- */


class MainToolBar : public QToolBar {
public:
    explicit MainToolBar(QWidget* parent = nullptr);
    void retranslate();     /* after a change of language */
    void refresh();         /* run/pause, stop: from the emulator's state */

private:
    QToolButton* mediaButton(const char* icon, const QString& label, FrontendMenu which);

    QAction *runPause, *stop, *softReset, *hardReset, *shot, *fullscreen;
    QAction *settings, *mixer, *controls, *debugger;
    QToolButton *cart1, *cart2, *diskA, *diskB, *tape, *hd;
    int running = -1;
};

class Lamp;

class StatusStrip : public QWidget {
public:
    explicit StatusStrip(QWidget* parent = nullptr);
    void retranslate();
    void refresh();         /* lamps and figures, polled while shown */
    QSize sizeHint() const override;

protected:
    bool eventFilter(QObject* o, QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void relayout();

    std::vector<Lamp*> lamps;
    QLabel *machine, *screenMode, *fps, *cpu, *speed;
    QString machineName;
    int lastWidths = 0;
};

/* Shown or hidden from Window (QSettings, window/toolbar and window/statusbar). */
bool toolbarWanted();
bool statusBarWanted();
void setChromeWanted(bool toolbar, bool statusBar);
/* Window > Fit to window: the picture stretched to the window instead of
** the zoom's whole pixels (window/fit). */
bool fitWanted();
void setFitWanted(bool fit);
/* Pixels per MSX pixel for the screen, 0: fill the window. */
int  screenZoom();

/* ---- Skinned window body (QtTheme.cpp) ------------------------------------------ */

/* The client area: the theme page artwork, with the menu bar and the
** emulated screen placed where the page wants them. Without a page it is a
** plain menu bar over the screen. */
class ThemeView : public QWidget {
    Q_OBJECT
public:
    explicit ThemeView(QWidget* parent = nullptr);

    QMenuBar*     menuBar() const { return bar; }
    ScreenWidget* screen() const { return screenWidget; }
    ThemePage*    currentPage() const { return page; }
    int  menuHeight() const;
    void setPage(ThemePage* page);      /* NULL: plain layout */
    void setScreenRect(const QRect& r);
    void setActive(bool active);
    void layoutPlain();
    /* Toolbar and status bar heights of the plain window as now shown. */
    int  chromeHeight() const;
    void retranslateChrome();

protected:
    void paintEvent(QPaintEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;

private:
    void refresh();
    void paintTheme(const std::function<void(QPainter*)>& fn);

    ThemePage*    page = nullptr;
    QImage        canvas;
    QMenuBar*     bar;
    ScreenWidget* screenWidget;
    MainToolBar*  toolbar;
    StatusStrip*  status;
    QTimer*       timer;
    QTimer*       chromeTimer;
    bool          painting = false;
};

/* Classic, Classic Dark (built in); "Qt" in settings.themeName means no skin. */
std::vector<ThemeCollection*>& themeList();

/* ---- Main window -------------------------------------------------------------- */

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();

    ScreenWidget* screen() const { return view->screen(); }
    QMenuBar*     menus() const { return view->menuBar(); }
    ThemeView*    themeView() const { return view; }
    void applyWindowSettings();
    void fitZoomToScreen();
    QSize sizeForZoom(int zoom) const;
    void rebuildMenuBar();
    void popupMenu(FrontendMenu menu, int x = -1, int y = -1);
    void updateTitle();

protected:
    void closeEvent(QCloseEvent* e) override;
    void changeEvent(QEvent* e) override;

private:
    ThemeView* view;
};

MainWindow* mainWindow();

/* Fills `menu` with one of the shared blueMSX menus. */
void fillMenu(QMenu* menu, FrontendMenu which);

/* ---- Dialogs (QtDialogs.cpp) ------------------------------------------------- */

int  chooseFile(const FrontendFileRequest* req, char* out, int outSize);
int  chooseFromList(FrontendListRequest* req);
void showMessage(FrontendMessageKind kind, const QString& text);
int  askQuestion(FrontendMessageKind kind, const char* title, const char* text,
                 const char* const* buttons, int count, int defaultIndex, int cancelIndex);
void openDialog(FrontendDialog dialog, int arg);
void openDebugger();
void openTrainer();     /* QtTrainer.cpp */
void startTraceLog();   /* QtTraceLog.cpp */
void openTraceLog();
void openKeyEditor();     /* QtKeyEditor.cpp */
void openDetailedMixer(); /* QtDetailedMixer.cpp */
void openLiveMidiMixer(); /* QtLiveMidiMixer.cpp */
void toggleControlDeck(); /* QtControlDeck.cpp */
int  controlDeckOpen();
void controlDeckStart();  /* opens it if it was open at the last exit */
void controlDeckAppExit();
void openMachineEditor(); /* QtMachineEditor.cpp */
/* Agent Control (QtAgent.cpp). */
void openAgentActivity();
void agentActivityChanged();
int  agentWake();
/* Brings open dialogs in step with the properties (after menus, shortcuts). */
void refreshDialogs();

/* QtProperties.cpp, QtShortcuts.cpp */
void openProperties(int page);
void refreshProperties();
void openShortcutEditor();

/* ---- Shared look (QtStyle.cpp) ------------------------------------------------ */

/* The desktop's style and palette with QblueMSX's accent; call once, after
** QApplication exists. Follows the desktop between light and dark. */
void   styleInit();
bool   isDarkPalette(const QPalette& pal);
/* The accent as ink (text, marks, lit indicators) for the current palette. */
QColor accentColor();
/* JetBrains Mono (bundled) for numbers, registers and addresses; pointSize
** <= 0 keeps the system fixed font's size. */
QFont  monoFont(qreal pointSize = -1);
/* A bundled line icon (Resources/icons/NAME.svg) drawn in the palette's
** text colour, sharp at any size and pixel density. */
QIcon  lineIcon(const char* name);
/* A blueMSX text for a check box or group title: the Win32 dialogs' leading
** spaces and trailing colon removed. */
QString cleanTitle(const char* text);

/* ---- Scripted checks (QtTest.cpp) --------------------------------------------- */

void testStart();

}

#endif
