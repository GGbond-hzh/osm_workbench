#pragma once

#include <QDialog>
#include <functional>

class QCheckBox;
class QLabel;
class QJsonObject;

namespace app {

// Application-modal confirmation for an external MCP call that changes the map
// view (zoom / focus / select). Shown without a nested event loop so the
// socket that issued the request stays responsive.
class McpApprovalDialog final : public QDialog {
public:
    explicit McpApprovalDialog(QWidget *parent = nullptr);
    void setAnswerHandler(std::function<void(bool allow, bool remember)> handler);
    void request(const QJsonObject &request);
    void dismiss();

private:
    void answer(bool allow, bool remember);
    QLabel *m_heading = nullptr;
    QLabel *m_label = nullptr;
    QCheckBox *m_remember = nullptr;
    std::function<void(bool, bool)> m_handler;
    bool m_answered = false;
};

} // namespace app
