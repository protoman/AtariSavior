#include "LevelMapWindow.hpp"
#include "EntityIcons.hpp"
#include "TileColors.hpp"

#include <QColor>
#include <QFont>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QScrollBar>
#include <QWheelEvent>
#include <cmath>
#include <QVBoxLayout>

#include <algorithm>

namespace editor {

namespace {

// HERO-atlas geometry: a room is the FULL mirrored stage (40 display columns
// x 12 display rows, the same mapping the level canvas uses), and linked
// rooms are drawn FLUSH — no gap, no link strip. A carved opening then shows
// as a real passage between two rooms, exactly like a HERO map sheet.
constexpr int kCols = 40;      // display columns (10 cells x 2, mirrored)
// 3x the readable minimum (user 2026-10-21): a room is a 480 x 216 canvas,
// so the scroll area shows a HERO-like sheet at a comfortable size.
constexpr int kColW = 12;      // px per display column
constexpr int kRows = 12;      // display rows (4 bands x 3 rows): the
                               // cave is 144 px = 12 x 12-px rows and a
                               // band is 36 lines = 3 rows (N=4)
constexpr int kRowH = 18;      // px per display row
constexpr int kRoomW = kCols * kColW;   // 480 px
constexpr int kRoomH = kRows * kRowH;   // 216 px
constexpr int kMargin = 16;
constexpr int kHeader = 22;
constexpr int kGrid = 15;      // C1: nibble 15 is the no-room sentinel

struct RoomView {
    int id = 0;
    int x = 0, y = 0;
    // Per drawn band (model row): the LEFT half as the model + side-1 (M1)
    // patches, the RIGHT half as its mirror + side-0 (ball) patches — the
    // halves differ whenever the room carries an async wall, so a single
    // mirrored half cannot draw it (2026-10-27).
    int left[hero::kRoomHeight][hero::kRoomWidth] = {};
    int right[hero::kRoomHeight][hero::kRoomWidth] = {};
    bool patchL[hero::kRoomHeight][hero::kRoomWidth] = {};
    bool patchR[hero::kRoomHeight][hero::kRoomWidth] = {};
    bool hotMid = false;       // model.mid_band_type != 0 (row 1 walls are hot)
    bool water = false;
    QColor bottom{24, 88, 176};   // room band COLUBK when water
    bool start = false;
    bool miner = false;
    float minerX = 0.0f;   // game px, only meaningful in the miner room
    float minerY = 0.0f;
    int extraMiners = 0;                // record type 15 count (tag)
    struct Marker { QPointF pos; QColor color; QString label; EntityIcon icon = EntityIcon::Unknown; bool lit = true; };
    std::vector<Marker> markers;        // every enemy / pickup / lamp (display col, stage row)
};

}  // namespace

// ---------------------------------------------------------------------------
// LevelMapView — the painting surface (read-only).
// ---------------------------------------------------------------------------
class LevelMapView : public QWidget {
public:
    explicit LevelMapView(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(2 * kMargin + kGrid * kRoomW,
                       kHeader + 2 * kMargin + kGrid * kRoomH);
    }

    void SetData(std::vector<RoomView> rooms, int levelNumber,
                 QColor wall1, QColor wall2) {
        m_rooms = std::move(rooms);
        m_level = levelNumber;
        m_wall1 = wall1;
        m_wall2 = wall2;
        int maxX = 0, maxY = 0;
        for (const RoomView& r : m_rooms) {
            maxX = std::max(maxX, r.x);
            maxY = std::max(maxY, r.y);
        }
        m_baseW = 2 * kMargin + (maxX + 1) * kRoomW;
        m_baseH = kHeader + 2 * kMargin + (maxY + 1) * kRoomH + 18;
        ApplyZoom();
        update();
    }

protected:
    // Ctrl + mouse wheel zooms the map around the cursor; a plain wheel scrolls.
    void wheelEvent(QWheelEvent* e) override {
        if (!(e->modifiers() & Qt::ControlModifier)) { e->ignore(); return; }
        const double steps = e->angleDelta().y() / 120.0;
        if (steps == 0.0) { e->accept(); return; }
        const double old = m_zoom;
        m_zoom = std::clamp(m_zoom * std::pow(1.15, steps), 0.15, 4.0);
        if (m_zoom == old) { e->accept(); return; }
        QScrollArea* sa = nullptr;
        for (QWidget* w = parentWidget(); w && !sa; w = w->parentWidget())
            sa = qobject_cast<QScrollArea*>(w);
        const QPointF pos = e->position();            // widget coords before the resize
        const QPointF logical = pos / old;
        ApplyZoom();
        if (sa) {
            const QPointF viewportPos = mapTo(sa->viewport(), pos.toPoint());
            sa->horizontalScrollBar()->setValue((int)(logical.x() * m_zoom - viewportPos.x()));
            sa->verticalScrollBar()->setValue((int)(logical.y() * m_zoom - viewportPos.y()));
        }
        e->accept();
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(12, 12, 20));
        p.scale(m_zoom, m_zoom);

        for (const RoomView& r : m_rooms) {
            const int ox = kMargin + r.x * kRoomW;
            const int oy = kHeader + kMargin + r.y * kRoomH;
            // Display column -> model cell (2 cols per cell); each half has
            // its own tile grid (see RoomView).
            for (int row = 0; row < kRows; ++row) {
                // 12-px display rows per DRAWN band: 36 lines / 12 = 3
                // (was /4 while a band was 48 lines of 4 rows).
                const int band = row / 3;
                for (int dcol = 0; dcol < kCols; ++dcol) {
                    const bool rightHalf = dcol >= kCols / 2;
                    const int cell = (rightHalf ? dcol - kCols / 2 : dcol) / 2;
                    const int tile = rightHalf ? r.right[band][cell]
                                               : r.left[band][cell];
                    const bool patch = rightHalf ? r.patchR[band][cell]
                                                 : r.patchL[band][cell];
                    QColor col = editor::TileColor(tile, band, m_wall1, m_wall2);
                    // Same overrides as MapCanvas::paintEvent: a hot middle
                    // band makes its walls hot (feature/door tiles keep their
                    // own colour); open air on a water room's last band shows
                    // the room's band colour.
                    const bool featureTile =
                        tile == (int)hero::TileType::PHASE ||
                        tile == (int)hero::TileType::HCRUNCH ||
                        tile == (int)hero::TileType::LOCKED_DOOR;
                    if (r.hotMid && band == 1 && tile != (int)hero::TileType::AIR
                            && !featureTile && !patch) {
                        col = editor::TileColor((int)hero::TileType::HOT_ROCK_WALL,
                                                band, m_wall1, m_wall2);
                    }
                    // The game (and MapCanvas) paint the water only over the bottom
                    // THIRD of the band (36 lines: the last 12); above it the band
                    // is open air a raft floats in. 3 display rows per band, so the
                    // band's last row is the water.
                    if (r.water && band == hero::kRoomHeight - 1 && row % 3 == 2
                            && tile == (int)hero::TileType::AIR) {
                        col = r.bottom;
                    }
                    p.fillRect(ox + dcol * kColW, oy + row * kRowH,
                               kColW, kRowH, col);
                    if (tile == (int)hero::TileType::PHASE && (dcol & 1) == 0) {
                        p.setPen(QPen(PhaseBorderColor(), 2));
                        p.setBrush(Qt::NoBrush);
                        p.drawRect(QRect(ox + dcol * kColW + 1, oy + row * kRowH + 1, 2 * kColW - 2, kRowH - 2));
                    }
                    if (tile == (int)hero::TileType::LOCKED_DOOR)
                        DrawDoorBars(p, QRectF(ox + dcol * kColW, oy + row * kRowH, kColW, kRowH));
                }
            }
            // Async patches get the editor's cyan outline (one cell wide, the
            // whole band tall) so they read as the room's own async walls.
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(0, 210, 255), 2));
            for (int band = 0; band < hero::kRoomHeight; ++band) {
                for (int c = 0; c < hero::kRoomWidth; ++c) {
                    if (r.patchL[band][c]) {
                        p.drawRect(ox + 2 * c * kColW, oy + band * 3 * kRowH,
                                   2 * kColW, 3 * kRowH);
                    }
                    if (r.patchR[band][c]) {
                        p.drawRect(ox + (kCols / 2 + 2 * c) * kColW,
                                   oy + band * 3 * kRowH, 2 * kColW, 3 * kRowH);
                    }
                }
            }
            // Crusher: arrows pointing INWARD on both sides of its band (the shutter
            // closes from both outer walls).
            {
                QFont af = font();
                af.setPixelSize(16);
                af.setBold(true);
                p.setFont(af);
                p.setPen(QColor(255, 255, 255));
                for (int band = 0; band < hero::kRoomHeight; ++band) {
                    bool crush = false;
                    for (int c = 0; c < hero::kRoomWidth; ++c)
                        crush = crush || r.left[band][c] == (int)hero::TileType::HCRUNCH;
                    if (!crush) continue;
                    const int by = oy + band * 3 * kRowH;
                    const QRect lr(ox, by, 4 * kColW, 3 * kRowH);
                    const QRect rr(ox + (kCols - 4) * kColW, by, 4 * kColW, 3 * kRowH);
                    p.drawText(lr, Qt::AlignCenter, QString::fromUtf8("\u2192"));
                    p.drawText(rr, Qt::AlignCenter, QString::fromUtf8("\u2190"));
                }
            }
            // Miner at its game position (room px -> display grid).
            if (r.miner) {
                const int mx = ox + (int)(r.minerX * 2.0f) * kColW;
                const int my = oy + (int)r.minerY * kRowH;
                DrawEntityMarker(p, EntityIcon::Miner, QRectF(mx - kColW / 2.0, my - 3, 2.0 * kColW, 2.0 * kColW), "M");
            }
            // Every enemy / pickup / lamp, with the same colours and letters as
            // the room editor (x = display column, y = stage row).
            {
                QFont mf = font();
                mf.setPixelSize(10);
                mf.setBold(true);
                p.setFont(mf);
                for (const RoomView::Marker& m : r.markers) {
                    // the picture (same as the tool list), its letter under it
                    const double side = 2.0 * kColW;
                    const QRectF ir(ox + m.pos.x() * kColW - kColW, oy + m.pos.y() * kRowH - 3, side, side);
                    DrawEntityMarker(p, m.icon, ir, m.label, m.lit);
                }
            }
            QFont small = font();
            small.setPixelSize(11);
            small.setBold(true);
            p.setFont(small);
            QString tag = QString::number(r.id + 1);   // user counts from 1
            if (r.start) tag += "S";
            if (r.miner) tag += "M";
            if (r.extraMiners) tag += QString("m%1").arg(r.extraMiners);
            const QRect tagRect(ox + 2, oy + 2, 14 + 8 * tag.size(), 14);
            p.fillRect(tagRect, QColor(0, 0, 0, 170));
            p.setPen(QColor(235, 235, 240));
            p.drawText(tagRect.adjusted(3, 1, 0, 0), Qt::AlignLeft, tag);
        }

        // Room divider guides (user 2026-10-21, HERO atlas style): a grid of
        // room-sized cells across the whole canvas. Drawn ON TOP of the rooms
        // so a passage keeps a visible seam at the room border.
        p.setPen(QPen(QColor(125, 125, 150), 1));
        const int lw = (int)(width() / m_zoom) + 1, lh = (int)(height() / m_zoom) + 1;
        for (int x = kMargin; x <= lw; x += kRoomW)
            p.drawLine(x, 0, x, lh);
        for (int y = kHeader + kMargin; y <= lh; y += kRoomH)
            p.drawLine(0, y, lw, y);

        p.setPen(QColor(220, 220, 230));
        QFont head = font();
        head.setPixelSize(11);
        p.setFont(head);
        p.drawText(kMargin, kHeader - 6,
                   QString("Level %1 map — %2 rooms (linked rooms are flush)")
                       .arg(m_level).arg((int)m_rooms.size()));
    }

private:
    void ApplyZoom() {
        setMinimumSize((int)(m_baseW * m_zoom), (int)(m_baseH * m_zoom));
        resize(minimumSize().expandedTo(size()));
        update();
    }
    double m_zoom = 1.0;
    int m_baseW = 2 * kMargin + kGrid * kRoomW;
    int m_baseH = kHeader + 2 * kMargin + kGrid * kRoomH;
    std::vector<RoomView> m_rooms;
    int m_level = 1;
    QColor m_wall1{160, 160, 170};
    QColor m_wall2{120, 170, 130};
};

// ---------------------------------------------------------------------------
// LevelMapWindow — scrollable dialog wrapper.
// ---------------------------------------------------------------------------
LevelMapWindow::LevelMapWindow(QWidget* parent) : QDialog(parent) {
    setWindowTitle("Level Map");
    resize(1000, 760);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    layout->addWidget(m_scroll);
    m_view = new LevelMapView(m_scroll);
    m_scroll->setWidget(m_view);
}

QPixmap LevelMapWindow::RenderPixmap() {
    m_view->resize(m_view->minimumSize());
    QPixmap pix(m_view->size());
    pix.fill(QColor(12, 12, 20));
    m_view->render(&pix);
    return pix;
}

void LevelMapWindow::SetLevel(const hero::LevelData& level,
                              const std::vector<hero::ModelData>& models,
                              int levelNumber) {
    std::vector<RoomView> rooms;
    rooms.reserve(level.rooms.size());
    const int minerRoom = level.miner_room & 0x7F;
    for (const hero::RoomData& room : level.rooms) {
        const hero::ModelData* model = nullptr;
        for (const hero::ModelData& m : models) {
            if (m.id == room.model_id) { model = &m; break; }
        }
        RoomView v;
        v.id = room.room_id;
        v.x = room.room_x;
        v.y = room.room_y;
        v.start = (room.room_id == level.start_room);
        v.miner = (room.room_id == minerRoom);
        v.water = room.bottom_band;
        v.minerX = level.miner_x;   // CELL units (display col = x * 2)
        v.minerY = level.miner_y;   // display row (kernel: 7 = 84 px)
        for (const hero::EnemyData& e : room.enemies) {
            QColor c(200, 200, 200);
            QString label = "?";
            switch (static_cast<hero::EnemyType>(e.type)) {
                case hero::EnemyType::SPIDER: c = QColor(240, 200, 0); label = "S"; break;
                case hero::EnemyType::BAT: c = QColor(220, 40, 60); label = "B"; break;
                case hero::EnemyType::SNAKE: c = QColor(40, 200, 40); label = "K"; break;
                case hero::EnemyType::TENTACLE: c = QColor(200, 60, 200); label = "T"; break;
                case hero::EnemyType::GIANT_MOTH: c = QColor(190, 160, 120); label = "M"; break;
                case hero::EnemyType::KEY: c = QColor(255, 215, 0); label = "Y"; break;
                case hero::EnemyType::RAFT: c = QColor(80, 170, 80); label = "R"; break;
                case hero::EnemyType::POWER_CELL:
                    if (e.dir < 0) { c = QColor(240, 130, 40); label = "+2"; }   // bomb pack
                    else { c = QColor(60, 200, 230); label = "E"; }
                    break;
                case hero::EnemyType::EXTRA_MINER:
                    c = QColor(255, 140, 180); label = "M2"; ++v.extraMiners; break;
                default: break;
            }
            v.markers.push_back({QPointF(e.x, e.y), c, label, IconForEnemy(e.type, e.dir)});
        }
        for (const hero::LampData& l : room.lamps)
            v.markers.push_back({QPointF(l.x, l.y), QColor(255, 230, 80), "L", EntityIcon::Lamp, l.lit});
        // Model shape, the room's feature cells (phase / hcrunch), then the
        // two halves: right = mirror of the left, async patches on their own
        // side (side 0 = right/ball, side 1 = left/M1, col = the half's own
        // cell index — the same convention as MapCanvas::BuildRightRows).
        int base[hero::kRoomHeight][hero::kRoomWidth] = {};
        if (model) {
            const int w = model->width > 0 ? model->width : hero::kRoomWidth;
            for (int row = 0; row < hero::kRoomHeight; ++row)
                for (int c = 0; c < hero::kRoomWidth; ++c) {
                    const int idx = row * w + c;
                    if (idx < (int)model->tiles.size())
                        base[row][c] = model->tiles[idx];
                }
            v.hotMid = model->mid_band_type != 0;
        }
        for (const auto& feat : room.feature_cells) {
            if (feat.size() < 3) continue;
            const int row = feat[0], col = feat[1];
            if (row < 0 || row >= hero::kRoomHeight
                    || col < 0 || col >= hero::kRoomWidth) continue;
            base[row][col] = feat[2];
        }
        for (int row = 0; row < hero::kRoomHeight; ++row)
            for (int c = 0; c < hero::kRoomWidth; ++c) {
                v.left[row][c] = base[row][c];
                v.right[row][c] = base[row][hero::kRoomWidth - 1 - c];
            }
        for (const auto& patch : room.asym_patches) {
            if (patch.size() < 3) continue;
            const int row = patch[0], col = patch[1], tile = patch[2];
            if (row < 0 || row >= hero::kRoomHeight
                    || col < 0 || col >= hero::kRoomWidth) continue;
            const int side = patch.size() == 4 ? patch[3] : 0;
            const int t = (tile == (int)hero::TileType::LOCKED_DOOR)
                              ? (int)hero::TileType::LOCKED_DOOR
                              : (int)hero::TileType::SOLID_WALL;
            if (side == 0) { v.right[row][col] = t; v.patchR[row][col] = true; }
            else           { v.left[row][col] = t;  v.patchL[row][col] = true; }
        }
        if (room.bottom_band)
            v.bottom = QColor(room.bottom_r, room.bottom_g, room.bottom_b);
        rooms.push_back(std::move(v));
    }
    m_view->SetData(std::move(rooms), levelNumber,
                    QColor(level.wall_r, level.wall_g, level.wall_b),
                    QColor(level.wall2_r, level.wall2_g, level.wall2_b));
    setWindowTitle(QString("Level %1 Map").arg(levelNumber));
}

bool RenderLevelMapPng(const hero::LevelData& level,
                       const std::vector<hero::ModelData>& models,
                       int levelNumber, const QString& path) {
    LevelMapWindow window;          // same code path as the View -> Map window
    window.SetLevel(level, models, levelNumber);
    const QPixmap pix = window.RenderPixmap();
    return pix.save(path);
}

}  // namespace editor
