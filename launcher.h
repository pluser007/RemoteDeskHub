#ifndef LAUNCHER_H
#define LAUNCHER_H

#include "session.h"
#include <QWidget>
#include <QList>

class QLineEdit;
class QListWidget;

// Alt+M quick launcher, 1Remote style
class Launcher : public QWidget
{
    Q_OBJECT
public:
    explicit Launcher(const QList<Session> &sessions, QWidget *parent = nullptr);
    void setSessions(const QList<Session> &sessions);

signals:
    void sessionActivated(const Session &s);

protected:
    void keyPressEvent(QKeyEvent *) override;
    void showEvent(QShowEvent *) override;

private slots:
    void onTextChanged(const QString &text);

private:
    QList<Session> m_all;
    QList<Session> m_filtered;
    QLineEdit *m_search = nullptr;
    QListWidget *m_list = nullptr;
};

#endif // LAUNCHER_H
