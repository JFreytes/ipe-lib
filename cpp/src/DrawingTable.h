#ifndef IPE_LIBRARY_DRAWING_TABLE_H
#define IPE_LIBRARY_DRAWING_TABLE_H

#include <QTableWidget>

#include <functional>

class DrawingTable : public QTableWidget {
public:
    using QTableWidget::QTableWidget;
    std::function<void()> dragSelected;

protected:
    void startDrag(Qt::DropActions) override {
        if (dragSelected) dragSelected();
    }
};

#endif
