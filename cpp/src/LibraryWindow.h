#ifndef IPE_LIBRARY_WINDOW_H
#define IPE_LIBRARY_WINDOW_H

#include <QStringList>
#include <functional>

class QWidget;

using ProcessStarter = std::function<bool(const QString&, const QStringList&)>;

QWidget* createLibraryWindow(ProcessStarter processStarter = {}, const QString& configFile = {});

#endif
