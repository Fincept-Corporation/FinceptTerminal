#include "screens/node_editor/palette/NodePalette.h"

#include "screens/node_editor/NodeTexts.h"
#include "services/workflow/NodeRegistry.h"
#include "ui/theme/Theme.h"

#include <QDrag>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>

#include <algorithm>

namespace fincept::workflow {

NodePalette::NodePalette(QWidget* parent) : QWidget(parent) {
    setFixedWidth(240);
    setObjectName("nodePalette");
    build_ui();
    // Rows are sized from the font and coloured per node type: rebuild them —
    // but only while the palette is on screen. The rebuild creates three widgets
    // per node type (about 780 in all) and Qt styles every new widget on the
    // next turn of the event loop, shown or not: with the Node Editor merely
    // open behind another tab that was ~0.3 s of every theme or font change,
    // measured. A hidden palette rebuilds when it is next shown instead.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this, [this](const ui::ThemeTokens&) {
        if (isVisible())
            rebuild_categories(search_input_->text());
        else
            rebuild_pending_ = true;
    });
}

void NodePalette::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (rebuild_pending_) {
        rebuild_pending_ = false;
        rebuild_categories(search_input_ ? search_input_->text() : QString());
    }
}

void NodePalette::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Header ─────────────────────────────────────────────────────
    auto* header = new QWidget(this);
    header->setMinimumHeight(34);
    header->setStyleSheet(QString("background: %1;").arg(ui::colors::BG_RAISED()));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(10, 0, 10, 0);
    header_title_ = new QLabel(tr("NODES"));
    header_title_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px;"
                                         "font-weight: bold; letter-spacing: 0.5px;")
                                     .arg(ui::colors::AMBER()));
    hl->addWidget(header_title_);
    hl->addStretch();
    root->addWidget(header);

    // ── Separator ──────────────────────────────────────────────────
    auto* sep = new QFrame;
    sep->setFixedHeight(1);
    sep->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BORDER_MED()));
    root->addWidget(sep);

    // ── Search bar ─────────────────────────────────────────────────
    auto* search_wrap = new QWidget(this);
    search_wrap->setStyleSheet(QString("background: %1;").arg(ui::colors::BG_SURFACE()));
    auto* sl = new QHBoxLayout(search_wrap);
    sl->setContentsMargins(8, 6, 8, 6);

    search_input_ = new QLineEdit;
    search_input_->setPlaceholderText(tr("Search nodes..."));
    search_input_->setStyleSheet(
        QString("QLineEdit {"
                "  background: %1; color: %2; border: 1px solid %3;"
                "  font-size: " + fincept::ui::fonts::px(-2) + "px; padding: 4px 8px;"
                "}"
                "QLineEdit:focus { border: 1px solid %4; }")
            .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER()));
    sl->addWidget(search_input_);
    root->addWidget(search_wrap);

    connect(search_input_, &QLineEdit::textChanged, this, &NodePalette::rebuild_categories);

    // ── Scrollable categories ──────────────────────────────────────
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QString("QScrollArea { background: %1; border: none; }"
                                  "QScrollBar:vertical {"
                                  "  background: %1; width: 6px; margin: 0;"
                                  "}"
                                  "QScrollBar::handle:vertical {"
                                  "  background: %2; min-height: 20px;"
                                  "}"
                                  "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {"
                                  "  height: 0; background: none;"
                                  "}")
                              .arg(ui::colors::BG_SURFACE(), ui::colors::TEXT_DIM()));

    categories_container_ = new QWidget(this);
    // P7: rebuild_categories() runs on every keystroke in the search box and
    // recreates a button + icon + name label per node type. The button and name
    // skins are constant, so they live here (one parse, at construction) and the
    // rows only set an objectName. Only the icon keeps an inline stylesheet —
    // its colour is the per-category accent.
    categories_container_->setStyleSheet(
        QString("QPushButton#npNodeBtn {"
                "  background: %1; color: %2; border: none;"
                "  border-bottom: 1px solid %3;"
                "  font-size: " + fincept::ui::fonts::px(-3) + "px; text-align: left; padding: 0 10px;"
                "}"
                "QPushButton#npNodeBtn:hover { background: %3; color: %2; }"
                "QLabel#npNodeName { color: %2; font-size: " + fincept::ui::fonts::px(-3) + "px; background: transparent; }"
                "QLabel#npNodeName:disabled { color: %5; }"
                "QLabel#npCatCount { color: %4; font-size: " + fincept::ui::fonts::px(-4) + "px; background: transparent; }")
            .arg(ui::colors::BG_SURFACE(), ui::colors::TEXT_PRIMARY(), ui::colors::BG_HOVER(),
                 ui::colors::TEXT_SECONDARY(), ui::colors::TEXT_DIM()));
    categories_layout_ = new QVBoxLayout(categories_container_);
    categories_layout_->setContentsMargins(0, 0, 0, 0);
    categories_layout_->setSpacing(0);
    categories_layout_->addStretch();

    scroll->setWidget(categories_container_);
    root->addWidget(scroll, 1);

    rebuild_categories();
}

void NodePalette::rebuild_categories(const QString& filter) {
    // Remove existing category widgets (keep the trailing stretch)
    while (categories_layout_->count() > 1) {
        auto* item = categories_layout_->takeAt(0);
        if (item->widget()) {
            item->widget()->deleteLater();
        }
        delete item;
    }

    auto& registry = NodeRegistry::instance();
    QStringList cats = registry.categories();

    for (const auto& cat : cats) {
        auto nodes = registry.by_category(cat);

        // Filter nodes by search text
        QVector<NodeTypeDef> filtered;
        for (const auto& n : nodes) {
            if (filter.isEmpty() || n.display_name.contains(filter, Qt::CaseInsensitive) ||
                n.description.contains(filter, Qt::CaseInsensitive) ||
                n.type_id.contains(filter, Qt::CaseInsensitive) ||
                node_name_text(n).contains(filter, Qt::CaseInsensitive) ||
                node_description_text(n).contains(filter, Qt::CaseInsensitive)) {
                filtered.append(n);
            }
        }

        if (filtered.isEmpty())
            continue;

        // Nodes that cannot run in this build go last, shown disabled with the reason.
        std::stable_partition(filtered.begin(), filtered.end(),
                              [](const NodeTypeDef& n) { return n.unavailable_reason.isEmpty(); });

        // Category header
        auto* cat_header = new QWidget(categories_container_); // its final parent: no re-style on insert
        cat_header->setMinimumHeight(26);
        cat_header->setStyleSheet(QString("background: %1;").arg(ui::colors::BG_RAISED()));
        auto* chl = new QHBoxLayout(cat_header);
        chl->setContentsMargins(10, 0, 10, 0);
        auto* cat_label = new QLabel(node_category_text(cat).toUpper(), cat_header);
        // Node-type colours are chosen for the dark theme; legible() keeps them readable on light.
        const QString accent = ui::colors::legible(QColor(filtered.first().accent_color));
        cat_label->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px;"
                                         "font-weight: bold; letter-spacing: 0.5px;")
                                     .arg(accent));
        chl->addWidget(cat_label);

        auto* count_label = new QLabel(QString::number(filtered.size()), cat_header);
        count_label->setObjectName(QStringLiteral("npCatCount"));
        chl->addStretch();
        chl->addWidget(count_label);

        int insert_pos = categories_layout_->count() - 1; // before stretch
        categories_layout_->insertWidget(insert_pos, cat_header);

        // Node buttons
        for (const auto& n : filtered) {
            auto* btn = new QPushButton(categories_container_);
            btn->setObjectName(QStringLiteral("npNodeBtn"));
            btn->setFixedHeight(qMax(32, QFontMetrics(ui::fonts::font(-3)).height() + 12));
            btn->setCursor(Qt::OpenHandCursor);
            btn->setToolTip(node_description_text(n));
            btn->setAccessibleName(tr("Add %1 node — drag onto the canvas").arg(node_name_text(n)));

            // Layout inside button: icon + name
            auto* bl = new QHBoxLayout(btn);
            bl->setContentsMargins(10, 0, 8, 0);
            bl->setSpacing(6);

            auto* icon = new QLabel(n.icon_text, btn);
            icon->setMinimumWidth(20);
            icon->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-4) + "px;"
                                        "font-weight: bold;")
                                    .arg(accent));
            icon->setAttribute(Qt::WA_TransparentForMouseEvents);
            bl->addWidget(icon);

            auto* name = new QLabel(node_name_text(n), btn);
            name->setObjectName(QStringLiteral("npNodeName"));
            name->setAttribute(Qt::WA_TransparentForMouseEvents);
            bl->addWidget(name, 1);

            if (!n.unavailable_reason.isEmpty()) {
                // Cannot run in this build: listed so it can be found, but not draggable.
                btn->setEnabled(false);
                btn->setCursor(Qt::ForbiddenCursor);
                btn->setToolTip(tr("Unavailable — %1").arg(node_unavailable_text(n)));
                btn->setAccessibleName(tr("%1 node (unavailable)").arg(node_name_text(n)));
                icon->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-4) + "px;"
                                            "font-weight: bold;")
                                        .arg(ui::colors::TEXT_DIM()));
                categories_layout_->insertWidget(categories_layout_->count() - 1, btn);
                continue;
            }

            QString type_id = n.type_id;
            connect(btn, &QPushButton::pressed, this, [this, type_id]() { start_drag(type_id); });

            categories_layout_->insertWidget(categories_layout_->count() - 1, btn);
        }
    }
}

void NodePalette::start_drag(const QString& type_id) {
    auto& registry = NodeRegistry::instance();
    const auto* type_def = registry.find(type_id);

    auto* drag = new QDrag(this);
    auto* mime = new QMimeData;
    mime->setData("application/x-fincept-node-type", type_id.toUtf8());
    drag->setMimeData(mime);

    // Create drag preview pixmap
    QString label = type_def ? node_name_text(*type_def) : type_id;
    const QFont font = ui::fonts::font(-1, QFont::Bold);
    QFontMetrics fm(font);
    int text_w = fm.horizontalAdvance(label) + 20;
    int h = qMax(24, fm.height() + 8);

    QPixmap pixmap(text_w, h);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(ui::colors::BG_HOVER.get()));
    painter.drawRect(0, 0, text_w, h);

    // Accent left bar
    const QColor accent = type_def ? ui::colors::legible_color(QColor(type_def->accent_color))
                                   : QColor(ui::colors::AMBER.get());
    painter.setBrush(accent);
    painter.drawRect(0, 0, 3, h);

    // Text
    painter.setFont(font);
    painter.setPen(QColor(ui::colors::TEXT_PRIMARY.get()));
    painter.drawText(QRect(8, 0, text_w - 8, h), Qt::AlignVCenter, label);

    // Border
    painter.setPen(QPen(QColor(ui::colors::BORDER_MED.get()), 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(0, 0, text_w - 1, h - 1);
    painter.end();

    drag->setPixmap(pixmap);
    drag->setHotSpot(QPoint(text_w / 2, h / 2));
    drag->exec(Qt::CopyAction);
}

void NodePalette::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void NodePalette::retranslateUi() {
    if (header_title_)
        header_title_->setText(tr("NODES"));
    if (search_input_)
        search_input_->setPlaceholderText(tr("Search nodes..."));
    // Category headers and node buttons show NodeRegistry texts in the current language.
    rebuild_categories(search_input_ ? search_input_->text() : QString());
}

} // namespace fincept::workflow
