#pragma once
// One picture per entity, shared by the Entity Tools list (MainWindow), the level map viewer
// (LevelMapWindow) and the door tiles of the room canvas (MapCanvas). 2026-12-09 (user): the tool
// palette and the world viewer showed different colours and plain balloons with letters, which was
// confusing - every entity now has ONE colour and ONE drawing, and the letter label goes under it.
#include <QCoreApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QHash>
#include <QPixmap>
#include <algorithm>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRect>
#include <QRectF>
#include <QString>

#include "LevelData.hpp"

namespace editor {

enum class EntityIcon {
    Spider, Bat, Snake, Tentacle, Moth, Key, Raft, Cell, Pack, Miner, Miner2, Lamp, Door, Phase, Crunch, Unknown
};

inline EntityIcon IconForEnemy(int type, int dir) {
    switch (static_cast<hero::EnemyType>(type)) {
        case hero::EnemyType::SPIDER: return EntityIcon::Spider;
        case hero::EnemyType::BAT: return EntityIcon::Bat;
        case hero::EnemyType::SNAKE: return EntityIcon::Snake;
        case hero::EnemyType::TENTACLE: return EntityIcon::Tentacle;
        case hero::EnemyType::GIANT_MOTH: return EntityIcon::Moth;
        case hero::EnemyType::KEY: return EntityIcon::Key;
        case hero::EnemyType::RAFT: return EntityIcon::Raft;
        case hero::EnemyType::POWER_CELL: return dir < 0 ? EntityIcon::Pack : EntityIcon::Cell;
        case hero::EnemyType::EXTRA_MINER: return EntityIcon::Miner2;
        default: return EntityIcon::Unknown;
    }
}

inline QColor EntityIconColor(EntityIcon k) {
    switch (k) {
        case EntityIcon::Spider: return QColor(240, 200, 0);
        case EntityIcon::Bat: return QColor(220, 40, 60);
        case EntityIcon::Snake: return QColor(40, 200, 40);
        case EntityIcon::Tentacle: return QColor(200, 60, 200);
        case EntityIcon::Moth: return QColor(190, 160, 120);
        case EntityIcon::Key: return QColor(255, 215, 0);
        case EntityIcon::Raft: return QColor(150, 90, 30);
        case EntityIcon::Cell: return QColor(60, 200, 230);
        case EntityIcon::Pack: return QColor(240, 130, 40);
        case EntityIcon::Miner:
        case EntityIcon::Miner2: return QColor(255, 140, 180);
        case EntityIcon::Lamp: return QColor(255, 230, 80);
        case EntityIcon::Door: return QColor(255, 200, 40);
        case EntityIcon::Phase: return QColor(0, 180, 90);
        case EntityIcon::Crunch: return QColor(0, 170, 200);
        default: return QColor(200, 200, 200);
    }
}

// The short text shown under the picture.
inline QString EntityIconLabel(EntityIcon k) {
    switch (k) {
        case EntityIcon::Spider: return "S";
        case EntityIcon::Bat: return "B";
        case EntityIcon::Snake: return "K";
        case EntityIcon::Tentacle: return "T";
        case EntityIcon::Moth: return "M";
        case EntityIcon::Key: return "Y";
        case EntityIcon::Raft: return "R";
        case EntityIcon::Cell: return "E";
        case EntityIcon::Pack: return "+2";
        case EntityIcon::Miner: return "M";
        case EntityIcon::Miner2: return "M2";
        case EntityIcon::Lamp: return "L";
        case EntityIcon::Door: return "D";
        case EntityIcon::Phase: return "P";
        case EntityIcon::Crunch: return "C";
        default: return "?";
    }
}

inline QString EntityIconFile(EntityIcon k) {
    switch (k) {
        case EntityIcon::Spider: return "spider";
        case EntityIcon::Bat: return "bat";
        case EntityIcon::Snake: return "snake";
        case EntityIcon::Tentacle: return "tentacle";
        case EntityIcon::Moth: return "moth";
        case EntityIcon::Key: return "key";
        case EntityIcon::Raft: return "raft";
        case EntityIcon::Cell: return "cell";
        case EntityIcon::Pack: return "pack";
        case EntityIcon::Miner: return "miner";
        case EntityIcon::Miner2: return "miner2";
        case EntityIcon::Lamp: return "lamp";
        case EntityIcon::Door: return "door";
        case EntityIcon::Phase: return "phase";
        case EntityIcon::Crunch: return "crunch";
        default: return "unknown";
    }
}

// User-supplied art (art/entity_icons/<name>.png, found by walking up from the working directory and the
// executable): used instead of the drawn icon when present. `name` is also "thinwall" for the thin-wall cell.
inline const QPixmap& EntityArt(const QString& name) {
    static QHash<QString, QPixmap> cache;
    static QString dir;
    static bool searched = false;
    if (!searched) {
        searched = true;
        for (const QString& base : {QDir::currentPath(), QCoreApplication::applicationDirPath()}) {
            QDir d(base);
            for (int up = 0; up < 8; ++up) {
                if (QDir(d.filePath("art/entity_icons")).exists()) { dir = d.filePath("art/entity_icons"); break; }
                if (!d.cdUp()) break;
            }
            if (!dir.isEmpty()) break;
        }
    }
    auto it = cache.find(name);
    if (it == cache.end()) {
        QPixmap px;
        if (!dir.isEmpty()) px.load(dir + "/" + name + ".png");
        it = cache.insert(name, px);
    }
    return it.value();
}

// Golden jail bars: a dark cell with vertical gold bars and two rails (a locked door).
inline void DrawDoorBars(QPainter& p, const QRectF& r) {
    const QPixmap& art = EntityArt("door");
    if (!art.isNull()) {
        p.drawPixmap(r.toRect(), art);
        return;
    }
    p.save();
    p.setPen(Qt::NoPen);
    p.fillRect(r, QColor(32, 24, 8));
    const QColor gold(255, 200, 40), shade(170, 120, 10);
    const int bars = 3;
    const double bw = std::max(1.5, r.width() / 9.0);
    for (int i = 0; i < bars; ++i) {
        const double cx = r.left() + r.width() * (i + 0.5) / bars;
        p.fillRect(QRectF(cx - bw / 2, r.top(), bw, r.height()), gold);
        p.fillRect(QRectF(cx + bw / 2, r.top(), std::max(0.5, bw / 3), r.height()), shade);
    }
    const double rh = std::max(1.5, r.height() / 8.0);
    p.fillRect(QRectF(r.left(), r.top() + r.height() * 0.18, r.width(), rh), gold);
    p.fillRect(QRectF(r.left(), r.bottom() - r.height() * 0.18 - rh, r.width(), rh), gold);
    p.restore();
}

// Draws the picture inside `r` (any size; designed on a 32 x 32 grid). The caller draws the label.
inline void DrawEntityIcon(QPainter& p, EntityIcon k, const QRectF& r, bool lit = true) {
    {
        const QPixmap& art = EntityArt(EntityIconFile(k));
        if (!art.isNull() && k != EntityIcon::Door) {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.drawPixmap(r.toRect(), art);
            p.restore();
            return;
        }
    }
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.translate(r.topLeft());
    p.scale(r.width() / 32.0, r.height() / 32.0);
    const QColor c = EntityIconColor(k);
    const QColor dark = c.darker(220);
    auto pen = [&](const QColor& col, double w) {
        QPen pn(col, w, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pn);
    };
    switch (k) {
        case EntityIcon::Spider: {
            pen(c, 2.2);
            for (int s = -1; s <= 1; s += 2)
                for (int i = 0; i < 4; ++i) {
                    const double y = 11 + i * 4.2;
                    QPainterPath leg;
                    leg.moveTo(16, 16 + (i - 1.5) * 1.5);
                    leg.quadTo(16 + s * 9, y - 7, 16 + s * 13, y + 3);
                    p.setBrush(Qt::NoBrush);
                    p.drawPath(leg);
                }
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawEllipse(QPointF(16, 17), 6, 7.5);
            p.drawEllipse(QPointF(16, 9.5), 3.6, 3.6);
            p.setBrush(QColor(20, 20, 20));
            p.drawEllipse(QPointF(14.6, 9), 1, 1);
            p.drawEllipse(QPointF(17.4, 9), 1, 1);
            break;
        }
        case EntityIcon::Bat: {
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            QPainterPath w;
            w.moveTo(16, 13);
            w.quadTo(10, 4, 1.5, 8);
            w.quadTo(5, 12, 4, 20);
            w.quadTo(8, 16, 10.5, 21);
            w.quadTo(13, 18, 16, 24);
            w.quadTo(19, 18, 21.5, 21);
            w.quadTo(24, 16, 28, 20);
            w.quadTo(27, 12, 30.5, 8);
            w.quadTo(22, 4, 16, 13);
            p.drawPath(w);
            p.setBrush(dark);
            p.drawEllipse(QPointF(16, 15), 3.6, 5);
            p.setBrush(QColor(255, 230, 230));
            p.drawEllipse(QPointF(14.7, 14), 0.9, 0.9);
            p.drawEllipse(QPointF(17.3, 14), 0.9, 0.9);
            p.setBrush(c);
            QPolygonF ears;
            ears << QPointF(13.2, 11.5) << QPointF(13.7, 8) << QPointF(15.4, 10.6);
            p.drawPolygon(ears);
            QPolygonF ears2;
            ears2 << QPointF(18.8, 11.5) << QPointF(18.3, 8) << QPointF(16.6, 10.6);
            p.drawPolygon(ears2);
            break;
        }
        case EntityIcon::Snake: {
            QPainterPath s;
            s.moveTo(6, 26);
            s.cubicTo(6, 17, 26, 24, 24, 15);
            s.cubicTo(23, 9, 12, 14, 14, 8);
            pen(dark, 7.5);
            p.setBrush(Qt::NoBrush);
            p.drawPath(s);
            pen(c, 5.2);
            p.drawPath(s);
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawEllipse(QPointF(14, 7.5), 4.2, 3.6);
            p.setBrush(QColor(20, 20, 20));
            p.drawEllipse(QPointF(13, 6.8), 0.9, 0.9);
            pen(QColor(230, 40, 40), 1.2);
            p.drawLine(QPointF(10, 8.5), QPointF(6.5, 9.5));
            break;
        }
        case EntityIcon::Tentacle: {
            QPainterPath t;
            t.moveTo(16, 29);
            t.cubicTo(8, 24, 24, 20, 14, 15);
            t.cubicTo(8, 12, 18, 8, 15, 3);
            pen(dark, 7);
            p.setBrush(Qt::NoBrush);
            p.drawPath(t);
            pen(c, 4.6);
            p.drawPath(t);
            p.setPen(Qt::NoPen);
            p.setBrush(c.lighter(150));
            p.drawEllipse(QPointF(18.2, 22), 1.3, 1.3);
            p.drawEllipse(QPointF(11.6, 16), 1.3, 1.3);
            p.drawEllipse(QPointF(16.6, 9), 1.2, 1.2);
            break;
        }
        case EntityIcon::Moth: {
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawEllipse(QRectF(1.5, 5, 13, 13));
            p.drawEllipse(QRectF(17.5, 5, 13, 13));
            p.setBrush(c.darker(130));
            p.drawEllipse(QRectF(4, 15, 10, 11));
            p.drawEllipse(QRectF(18, 15, 10, 11));
            p.setBrush(QColor(70, 50, 30));
            p.drawEllipse(QRectF(14, 7, 4, 19));
            p.setBrush(QColor(240, 230, 200));
            p.drawEllipse(QPointF(8, 11), 2.2, 2.2);
            p.drawEllipse(QPointF(24, 11), 2.2, 2.2);
            pen(QColor(70, 50, 30), 1.3);
            p.drawLine(QPointF(15, 8), QPointF(11, 2));
            p.drawLine(QPointF(17, 8), QPointF(21, 2));
            break;
        }
        case EntityIcon::Key: {
            p.setBrush(Qt::NoBrush);
            pen(c, 4);
            p.drawEllipse(QPointF(10, 11), 5.6, 5.6);
            pen(c, 4);
            p.drawLine(QPointF(14.5, 15.5), QPointF(27, 28));
            pen(c, 3.4);
            p.drawLine(QPointF(22.8, 24), QPointF(26.8, 20));
            p.drawLine(QPointF(19.5, 20.7), QPointF(22.5, 17.7));
            break;
        }
        case EntityIcon::Raft: {
            p.setPen(Qt::NoPen);
            for (int i = 0; i < 3; ++i) {
                p.setBrush(i % 2 ? c.darker(120) : c);
                p.drawRoundedRect(QRectF(2, 8 + i * 6.5, 28, 5.2), 2.4, 2.4);
            }
            pen(QColor(90, 50, 15), 1.6);
            p.drawLine(QPointF(8, 6), QPointF(8, 28));
            p.drawLine(QPointF(24, 6), QPointF(24, 28));
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(40, 110, 200));
            p.drawRect(QRectF(0, 28, 32, 3));
            break;
        }
        case EntityIcon::Cell: {
            p.setPen(QPen(QColor(10, 40, 50), 1.5));
            p.setBrush(c);
            p.drawRoundedRect(QRectF(6, 8, 20, 21), 3.5, 3.5);
            p.setBrush(c.darker(130));
            p.drawRect(QRectF(12, 4, 8, 4.5));
            QPolygonF bolt;
            bolt << QPointF(17.5, 11) << QPointF(11, 20) << QPointF(15.5, 20) << QPointF(14, 27)
                 << QPointF(21.5, 17) << QPointF(17, 17) << QPointF(19, 11);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255));
            p.drawPolygon(bolt);
            break;
        }
        case EntityIcon::Pack: {
            p.setPen(QPen(QColor(60, 25, 0), 1.5));
            p.setBrush(QColor(50, 50, 55));
            p.drawEllipse(QPointF(15, 19), 10, 10);
            pen(QColor(190, 150, 90), 2.2);
            p.setBrush(Qt::NoBrush);
            QPainterPath f;
            f.moveTo(20, 11);
            f.quadTo(24, 6, 27, 6.5);
            p.drawPath(f);
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawEllipse(QPointF(27.5, 6), 2.6, 2.6);
            p.setBrush(QColor(255, 240, 160));
            p.drawEllipse(QPointF(27.5, 6), 1.1, 1.1);
            QFont f2 = p.font();
            f2.setBold(true);
            f2.setPixelSize(11);
            p.setFont(f2);
            p.setPen(c);
            p.drawText(QRectF(5, 12, 20, 14), Qt::AlignCenter, "+2");
            break;
        }
        case EntityIcon::Miner:
        case EntityIcon::Miner2: {
            p.setPen(QPen(QColor(60, 20, 30), 1.4));
            p.setBrush(QColor(255, 205, 170));
            p.drawEllipse(QPointF(16, 17), 8.5, 9);
            p.setBrush(QColor(255, 200, 40));
            QPainterPath hat;
            hat.moveTo(6.5, 14.5);
            hat.quadTo(16, -1, 25.5, 14.5);
            hat.closeSubpath();
            p.drawPath(hat);
            p.setBrush(QColor(255, 250, 200));
            p.drawEllipse(QPointF(16, 9.5), 2.6, 2.6);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(40, 20, 20));
            p.drawEllipse(QPointF(12.8, 18), 1.2, 1.4);
            p.drawEllipse(QPointF(19.2, 18), 1.2, 1.4);
            pen(QColor(200, 60, 80), 1.5);
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(12, 19, 8, 6), 200 * 16, 140 * 16);
            if (k == EntityIcon::Miner2) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(255, 255, 255));
                p.drawEllipse(QPointF(26.5, 26.5), 5.2, 5.2);
                QFont f2 = p.font();
                f2.setBold(true);
                f2.setPixelSize(8);
                p.setFont(f2);
                p.setPen(QColor(120, 20, 60));
                p.drawText(QRectF(21.3, 21.3, 10.4, 10.4), Qt::AlignCenter, "2");
            }
            break;
        }
        case EntityIcon::Lamp: {
            const QColor glow = lit ? c : QColor(110, 110, 110);
            p.setPen(Qt::NoPen);
            if (lit) {
                p.setBrush(QColor(255, 230, 80, 60));
                p.drawEllipse(QPointF(16, 12), 14, 14);
            }
            p.setBrush(glow);
            p.drawEllipse(QPointF(16, 12), 8, 8);
            p.setBrush(QColor(150, 150, 150));
            p.drawRoundedRect(QRectF(11.5, 19.5, 9, 6), 1.5, 1.5);
            p.setBrush(QColor(110, 110, 110));
            p.drawRect(QRectF(10, 25.5, 12, 3));
            break;
        }
        case EntityIcon::Door:
            DrawDoorBars(p, QRectF(5, 2, 22, 28));
            p.setPen(QPen(QColor(255, 200, 40), 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(5, 2, 22, 28));
            break;
        case EntityIcon::Phase: {
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawRect(QRectF(4, 3, 8, 26));
            p.setBrush(c.darker(160));
            p.drawRect(QRectF(20, 3, 8, 26));
            pen(c.lighter(160), 2);
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(20, 3, 8, 26));
            pen(QColor(255, 255, 255), 1.8);
            p.drawLine(QPointF(14, 10), QPointF(18, 16));
            p.drawLine(QPointF(18, 16), QPointF(14, 22));
            break;
        }
        case EntityIcon::Crunch: {
            p.setPen(Qt::NoPen);
            p.setBrush(c.darker(150));
            p.drawRect(QRectF(2, 3, 5, 26));
            p.drawRect(QRectF(25, 3, 5, 26));
            p.setBrush(c);
            QPolygonF a;
            a << QPointF(9, 9) << QPointF(15, 16) << QPointF(9, 23);
            QPolygonF b;
            b << QPointF(23, 9) << QPointF(17, 16) << QPointF(23, 23);
            p.drawPolygon(a);
            p.drawPolygon(b);
            break;
        }
        default:
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawEllipse(QRectF(4, 4, 24, 24));
            break;
    }
    p.restore();
}

// Picture with its label under it (used by the level map markers). `r` is the picture's box.
inline void DrawEntityMarker(QPainter& p, EntityIcon k, const QRectF& r, const QString& label,
                             bool lit = true) {
    DrawEntityIcon(p, k, r, lit);
    if (label.isEmpty()) return;
    p.save();
    QFont f = p.font();
    f.setBold(true);
    f.setPixelSize(std::max(8, (int)(r.height() * 0.46)));
    p.setFont(f);
    const QRectF tr(r.left() - r.width() * 0.5, r.bottom() - 1, r.width() * 2, r.height() * 0.62);
    p.setPen(QColor(0, 0, 0));
    for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
            if (dx || dy) p.drawText(tr.translated(dx, dy), Qt::AlignHCenter | Qt::AlignTop, label);
    p.setPen(QColor(255, 255, 255));
    p.drawText(tr, Qt::AlignHCenter | Qt::AlignTop, label);
    p.restore();
}

}  // namespace editor
