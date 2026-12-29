#ifndef SESSIONEDITOR_H
#define SESSIONEDITOR_H

#include "session.h"
#include <QDialog>

class QLineEdit;
class PasswordLineEdit;
class QComboBox;
class QSpinBox;
class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QStackedWidget;

class SessionEditor : public QDialog
{
    Q_OBJECT
public:
    enum class Action { Cancel, Save, Connect, SaveAndConnect };
    explicit SessionEditor(const Session &session, QWidget *parent = nullptr,
                           bool quickConnect = false);
    Session session() const;
    Action action() const { return m_action; }

private slots:
    void onProtocolChanged(int idx);
    void onResolutionPresetChanged(int idx);
    void onCustomResolutionChanged();
    void onAdaptWindowChanged(bool on);
    void onVncTunnelChanged(bool on);

private:
    Session m_orig;
    Action m_action = Action::Cancel;
    QLineEdit *m_name = nullptr;
    QComboBox *m_protocol = nullptr;
    QLineEdit *m_host = nullptr;
    QSpinBox *m_port = nullptr;
    QLineEdit *m_user = nullptr;
    PasswordLineEdit *m_password = nullptr;
    QLineEdit *m_group = nullptr;
    QLineEdit *m_tags = nullptr;
    QPlainTextEdit *m_notes = nullptr;
    QComboBox *m_resPreset = nullptr;
    QSpinBox *m_width = nullptr;
    QSpinBox *m_height = nullptr;
    QLabel *m_resPresetLabel = nullptr;
    QLabel *m_customResLabel = nullptr;
    QLabel *m_resXLabel = nullptr;
    QComboBox *m_depth = nullptr;
    QComboBox *m_desktopScale = nullptr;
    QCheckBox *m_rdpAdaptWindow = nullptr;
    QCheckBox *m_rdpAutoFullScreen = nullptr;
    QLineEdit *m_domain = nullptr;
    QLineEdit *m_keyFile = nullptr;
    QCheckBox *m_sshTunnel = nullptr;
    QSpinBox *m_tunnelPort = nullptr;
    QLabel *m_vncTunnelHint = nullptr;
    QLabel *m_vncPasswordLabel = nullptr;
    PasswordLineEdit *m_vncPassword = nullptr;
    QComboBox *m_vncEncoding = nullptr;
    QComboBox *m_vncCompressLevel = nullptr;
    QComboBox *m_vncQualityLevel = nullptr;
    QComboBox *m_vncCursorMode = nullptr;
    QWidget *m_rdpOpts = nullptr;
    QWidget *m_sshOpts = nullptr;
    QWidget *m_vncOpts = nullptr;
    QStackedWidget *m_protoStack = nullptr;
};

#endif // SESSIONEDITOR_H
