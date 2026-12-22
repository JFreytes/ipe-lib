#include "LibraryWindow.h"

#include <QApplication>
#include <QWidget>

#include <memory>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    const QString configFile = qEnvironmentVariable("IPE_LIBRARY_CONFIG");
    std::unique_ptr<QWidget> window(createLibraryWindow({}, configFile));
    window->show();
    return app.exec();
}
