#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QPixmap>
#include <QFileDialog>
#include <QFileInfo>
#include <QTextStream>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonArray>
#include <iostream>
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QImageWriter>
#include <QDebug>
#include <tiny_obj_loader.h>

#include "camera.h"
#include "constants.h"
#include "debug.h"
#include <chrono>


void MainWindow::keyPressEvent(QKeyEvent *e)
{
    switch(e->key())
    {
    //The key shortcuts for the other menu commands were set in Qt's GUI
    //editor. This one was implemented as a key press event for illustration purposes.
    case Qt::Key_Escape : on_actionQuit_Esc_triggered();  break;

    // translate
    case Qt::Key_W:  rasterizer.m_camera.translateZ(+TRANSLATE_STEP); break;
    case Qt::Key_S:  rasterizer.m_camera.translateZ(-TRANSLATE_STEP); break;
    case Qt::Key_A:  rasterizer.m_camera.translateX(-TRANSLATE_STEP); break;
    case Qt::Key_D:  rasterizer.m_camera.translateX(+TRANSLATE_STEP); break;
    case Qt::Key_Q:  rasterizer.m_camera.translateY(-TRANSLATE_STEP); break;
    case Qt::Key_E:  rasterizer.m_camera.translateY(+TRANSLATE_STEP); break;

    // rotate
    case Qt::Key_Up:    rasterizer.m_camera.rotateX(+ROTATE_STEP); break;
    case Qt::Key_Down:  rasterizer.m_camera.rotateX(-ROTATE_STEP); break;
    case Qt::Key_Left:  rasterizer.m_camera.rotateY(+ROTATE_STEP); break;
    case Qt::Key_Right: rasterizer.m_camera.rotateY(-ROTATE_STEP); break;
    case Qt::Key_Z:     rasterizer.m_camera.rotateZ(+ROTATE_STEP); break;
    case Qt::Key_X:     rasterizer.m_camera.rotateZ(-ROTATE_STEP); break;
    }

    auto start = std::chrono::high_resolution_clock::now();
    rendered_image = rasterizer.RenderScene();
    auto end = std::chrono::high_resolution_clock::now();
    DisplayQImage(rendered_image);

    std::chrono::duration<double, std::milli> duration = end - start;
    double fps = 1000.0 / duration.count();
    LOG(duration.count() << " ms | " << fps << " fps");
}


MainWindow::MainWindow(QWidget *parent) :
    QMainWindow(parent),
    ui(new Ui::MainWindow),
    rasterizer(std::vector<Polygon>())
{
    ui->setupUi(this);
    setFocusPolicy(Qt::StrongFocus);
    // Route mouse/wheel events from the QGraphicsView up to our handlers.
    ui->scene_display->installEventFilter(this);
    ui->scene_display->setMouseTracking(true);

    QString defaultScene = QDir(QCoreApplication::applicationDirPath())
                               .filePath("../../../../scenes/3D_wahoo.json");
    defaultScene = QDir::cleanPath(defaultScene);
    if (QFileInfo::exists(defaultScene)) {
        LoadSceneFromPath(defaultScene);
        // position as if W pressed 15x, E pressed 6x
        for (int i = 0; i < 15; i++) rasterizer.m_camera.translateZ(+TRANSLATE_STEP);
        for (int i = 0; i < 6;  i++) rasterizer.m_camera.translateY(+TRANSLATE_STEP);
        rendered_image = rasterizer.RenderScene();
        DisplayQImage(rendered_image);
    }
}

MainWindow::~MainWindow()
{
    delete ui;
}

void MainWindow::DisplayQImage(QImage &i)
{
    QPixmap pixmap(QPixmap::fromImage(i));
    graphics_scene.addPixmap(pixmap);
    graphics_scene.setSceneRect(pixmap.rect());
    ui->scene_display->setScene(&graphics_scene);
}

void MainWindow::LoadSceneFromPath(const QString &filename)
{
    std::vector<Polygon> polygons;

    int i = filename.length() - 1;
    while(QString::compare(filename.at(i), QChar('/')) != 0)
    {
        i--;
    }
    QString local_path = filename.left(i+1);

    QFile file(filename);
    if(!file.open(QIODevice::ReadOnly)){
        qWarning("Could not open the JSON file.");
        return;
    }
    QByteArray file_data = file.readAll();

    QJsonDocument jdoc(QJsonDocument::fromJson(file_data));
    QJsonArray objects = jdoc.object()["objects"].toArray();
    for(int i = 0; i < objects.size(); i++)
    {
        std::vector<glm::vec4> vert_pos;
        std::vector<glm::vec3> vert_col;
        QJsonObject obj = objects[i].toObject();
        QString type = obj["type"].toString();
        if(QString::compare(type, QString("custom")) == 0)
        {
            QString name = obj["name"].toString();
            QJsonArray pos = obj["vertexPos"].toArray();
            for(int j = 0; j < pos.size(); j++)
            {
                QJsonArray arr = pos[j].toArray();
                glm::vec4 p(arr[0].toDouble(), arr[1].toDouble(), arr[2].toDouble(), 1);
                vert_pos.push_back(p);
            }
            QJsonArray col = obj["vertexCol"].toArray();
            for(int j = 0; j < col.size(); j++)
            {
                QJsonArray arr = col[j].toArray();
                glm::vec3 c(arr[0].toDouble(), arr[1].toDouble(), arr[2].toDouble());
                vert_col.push_back(c);
            }
            Polygon p(name, vert_pos, vert_col);
            polygons.push_back(p);
        }
        else if(QString::compare(type, QString("regular")) == 0)
        {
            QString name = obj["name"].toString();
            int sides = obj["sides"].toInt();
            QJsonArray colorA = obj["color"].toArray();
            glm::vec3 color(colorA[0].toDouble(), colorA[1].toDouble(), colorA[2].toDouble());
            QJsonArray posA = obj["pos"].toArray();
            glm::vec4 pos(posA[0].toDouble(), posA[1].toDouble(), posA[2].toDouble(),1);
            float rot = obj["rot"].toDouble();
            QJsonArray scaleA = obj["scale"].toArray();
            glm::vec4 scale(scaleA[0].toDouble(), scaleA[1].toDouble(), scaleA[2].toDouble(),1);
            Polygon p(name, sides, color, pos, rot, scale);
            polygons.push_back(p);
        }
        else if(QString::compare(type, QString("obj")) == 0)
        {
            QString name = obj["name"].toString();
            QString objPath = local_path + obj["filename"].toString();
            Polygon p = LoadOBJ(objPath, name);
            QString texPath = local_path + obj["texture"].toString();
            p.SetTexture(new QImage(texPath));
            if(obj.contains(QString("normalMap")))
            {
                p.SetNormalMap(new QImage(local_path + obj["normalMap"].toString()));
            }
            polygons.push_back(p);
        }
    }

    rasterizer = Rasterizer(polygons);
    rendered_image = rasterizer.RenderScene();
    DisplayQImage(rendered_image);
}

void MainWindow::renderAndDisplay() {
    rendered_image = rasterizer.RenderScene();
    DisplayQImage(rendered_image);
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event) {
    if (obj != ui->scene_display)
        return QMainWindow::eventFilter(obj, event);

    if (event->type() == QEvent::MouseButtonPress) {
        auto *me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton) {
            m_lastMousePos = me->pos();
            m_dragging = true;
        }
        return true;
    }

    if (event->type() == QEvent::MouseMove && m_dragging) {
        auto *me = static_cast<QMouseEvent*>(event);
        const QPoint delta = me->pos() - m_lastMousePos;
        m_lastMousePos = me->pos();
        // 50 pixels of drag = one TRANSLATE_STEP of camera movement
        const float sensitivity = TRANSLATE_STEP / 50.f;
        rasterizer.m_camera.translateX( delta.x() * sensitivity);
        rasterizer.m_camera.translateY(-delta.y() * sensitivity);  // screen Y is flipped vs world Y
        renderAndDisplay();
        return true;
    }

    if (event->type() == QEvent::MouseButtonRelease) {
        m_dragging = false;
        return true;
    }

    if (event->type() == QEvent::Wheel) {
        auto *we = static_cast<QWheelEvent*>(event);
        // angleDelta().y() is 120 per notch; map each notch to one TRANSLATE_STEP forward/back
        const float steps = we->angleDelta().y() / 120.f;
        rasterizer.m_camera.translateZ(steps * TRANSLATE_STEP);
        renderAndDisplay();
        return true;
    }

    return QMainWindow::eventFilter(obj, event);
}

void MainWindow::on_actionLoad_Scene_triggered()
{
    QString filename = QFileDialog::getOpenFileName(0, QString("Load Scene File"), QDir::currentPath().append(QString("../..")), QString("*.json"));
    if (filename.isEmpty()) return;
    LoadSceneFromPath(filename);
}


Polygon MainWindow::LoadOBJ(const QString &file, const QString &polyName)
{
    Polygon p(polyName);
    QString filepath = file;
    std::vector<tinyobj::shape_t> shapes; std::vector<tinyobj::material_t> materials;
    std::string errors = tinyobj::LoadObj(shapes, materials, filepath.toStdString().c_str());
    std::cout << errors << std::endl;
    if(errors.size() == 0)
    {
        int min_idx = 0;
        //Read the information from the vector of shape_ts
        for(unsigned int i = 0; i < shapes.size(); i++)
        {
            std::vector<glm::vec4> pos, nor;
            std::vector<glm::vec2> uv;
            std::vector<float> &positions = shapes[i].mesh.positions;
            std::vector<float> &normals = shapes[i].mesh.normals;
            std::vector<float> &uvs = shapes[i].mesh.texcoords;
            for(unsigned int j = 0; j < positions.size()/3; j++)
            {
                pos.push_back(glm::vec4(positions[j*3], positions[j*3+1], positions[j*3+2],1));
            }
            for(unsigned int j = 0; j < normals.size()/3; j++)
            {
                nor.push_back(glm::vec4(normals[j*3], normals[j*3+1], normals[j*3+2],0));
            }
            for(unsigned int j = 0; j < uvs.size()/2; j++)
            {
                uv.push_back(glm::vec2(uvs[j*2], uvs[j*2+1]));
            }
            for(unsigned int j = 0; j < pos.size(); j++)
            {
                p.AddVertex(Vertex(pos[j], glm::vec3(255,255,255), nor[j], uv[j]));
            }

            std::vector<unsigned int> indices = shapes[i].mesh.indices;
            for(unsigned int j = 0; j < indices.size(); j += 3)
            {
                Triangle t;
                t.m_indices[0] = indices[j] + min_idx;
                t.m_indices[1] = indices[j+1] + min_idx;
                t.m_indices[2] = indices[j+2] + min_idx;
                p.AddTriangle(t);
            }

            min_idx += pos.size();
        }
    }
    else
    {
        //An error loading the OBJ occurred!
        std::cout << errors << std::endl;
    }
    return p;
}


void MainWindow::on_actionSave_Image_triggered()
{
    QString filename = QFileDialog::getSaveFileName(0, QString("Save Image"), QString("../.."), QString("*.bmp"));
    QString ext = filename.right(4);
    if(QString::compare(ext, QString(".bmp")) != 0)
    {
        filename.append(QString(".bmp"));
    }
    QImageWriter writer(filename);
    writer.setFormat("bmp");
    if(!writer.write(rendered_image))
    {
        qDebug() << writer.errorString();
    }
}

void MainWindow::on_actionEquilateral_Triangle_triggered()
{
    std::vector<glm::vec4> pos;
    pos.push_back(glm::vec4(384,382,0,1));
    pos.push_back(glm::vec4(256,160,0,1));
    pos.push_back(glm::vec4(128,382,0,1));

    std::vector<glm::vec3> col;
    col.push_back(glm::vec3(0,0,255));
    col.push_back(glm::vec3(0,255,0));
    col.push_back(glm::vec3(255,0,0));

    Polygon p(QString("Equilateral"), pos, col);

    p.ClearTriangles();

    Triangle t;
    for(unsigned int i = 0; i < 3; i++)
    {
        t.m_indices[i] = i;
    }

    p.AddTriangle(t);
    std::vector<Polygon> vec; vec.push_back(p);

    rasterizer = Rasterizer(vec);

    rendered_image = rasterizer.RenderScene();
    DisplayQImage(rendered_image);
}

void MainWindow::on_actionBenchmark_triggered()
{
    const int NUM_RENDERS = 100;
    double total_ms = 0.0;
    for (int i = 0; i < NUM_RENDERS; i++) {
        auto start = std::chrono::high_resolution_clock::now();
        rendered_image = rasterizer.RenderScene();
        auto end = std::chrono::high_resolution_clock::now();
        std::chrono::duration<double, std::milli> duration = end - start;
        total_ms += duration.count();
    }
    DisplayQImage(rendered_image);
    double avg_ms = total_ms / NUM_RENDERS;
    double avg_fps = 1000.0 / avg_ms;
    LOG("Benchmark (" << NUM_RENDERS << " renders): avg " << avg_ms << " ms | " << avg_fps << " fps");
}

void MainWindow::on_actionQuit_Esc_triggered()
{
    QApplication::exit();
}
