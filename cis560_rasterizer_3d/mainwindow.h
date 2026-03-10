#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QImage>
#include <QGraphicsScene>
#include <QPoint>
#include <polygon.h>
#include <rasterizer.h>

namespace Ui {
class MainWindow;
}

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = 0);
    ~MainWindow();

    void DisplayQImage(QImage &i);

    void keyPressEvent(QKeyEvent *e);
    bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
    void on_actionLoad_Scene_triggered();

    void on_actionSave_Image_triggered();

    void on_actionEquilateral_Triangle_triggered();

    void on_actionBenchmark_triggered();

    void on_actionQuit_Esc_triggered();

private:
    Ui::MainWindow *ui;
    Polygon LoadOBJ(const QString &file, const QString &polyName);
    void LoadSceneFromPath(const QString &filename);
    void renderAndDisplay();  // render + show, no timing log (used by mouse handlers)

    //This is used to display the QImage produced by RenderScene in the GUI
    QGraphicsScene graphics_scene;

    //This is the image rendered by your program when it loads a scene
    QImage rendered_image;

    //The instance of the Rasterizer used to render our scene
    Rasterizer rasterizer;

    // mouse drag state
    QPoint m_lastMousePos;
    bool   m_dragging = false;
};

#endif // MAINWINDOW_H
