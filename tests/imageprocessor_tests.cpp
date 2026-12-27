#include "imageprocessor.h"

#include <QPainter>
#include <QTransform>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>

using yagf::core::PreprocessSettings;
namespace core = yagf::core;
using yagf::processing::ImageProcessor;

int main()
{
    QImage clean(900, 650, QImage::Format_ARGB32);
    clean.fill(Qt::white);
    {
        QPainter painter(&clean);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::black);
        for (int line = 0; line < 7; ++line)
            for (int word = 0; word < 6; ++word)
                painter.drawRect(90 + word * 115, 80 + line * 75, 55 + (word % 3) * 11, 10);
    }
    const QImage skewed = clean.transformed(QTransform().rotate(4.0), Qt::SmoothTransformation);
    const auto assessment = ImageProcessor::assess(skewed);
    assert(assessment.has_value());
    assert(std::abs(assessment->skewDegrees - 4.0) < 1.5);
    const auto corrected = ImageProcessor::apply(skewed, {.deskewDegrees = assessment->skewDegrees});
    assert(corrected.has_value());
    const auto after = ImageProcessor::assess(*corrected);
    assert(after.has_value());
    assert(std::abs(after->skewDegrees) < 1.0);

    QImage faded(25, 25, QImage::Format_ARGB32);
    faded.fill(qRgb(200, 200, 200));
    for (int y = 4; y < 20; ++y)
        for (int x = 4; x < 20; ++x) faded.setPixel(x, y, qRgb(115, 115, 115));
    faded.setPixel(2, 2, Qt::black);
    const auto improved = ImageProcessor::apply(faded, {.autoContrast = true, .denoise = true});
    assert(improved.has_value());
    assert(qGray(improved->pixel(22, 22)) > 240);
    assert(qGray(improved->pixel(10, 10)) < 20);
    assert(qGray(improved->pixel(2, 2)) > 150);
    QImage faint(25, 25, QImage::Format_ARGB32);
    faint.fill(qRgb(205, 205, 205));
    for (int y = 4; y < 20; ++y)
        for (int x = 4; x < 20; ++x) faint.setPixel(x, y, qRgb(198, 198, 198));
    const auto restored = ImageProcessor::apply(faint, {.autoContrast = true});
    assert(restored.has_value());
    assert(qGray(restored->pixel(10, 10)) < 20);
    assert(qGray(restored->pixel(22, 22)) > 240);
    assert(!ImageProcessor::assess(QImage()).has_value());
    assert(!ImageProcessor::apply(clean, {.deskewDegrees = 25.0}).has_value());
    // Strong shadows make a global Otsu threshold classify much of the paper
    // as ink. Local binarization must still recover the text's actual tilt.
    QImage uneven(1200,900,QImage::Format_RGB32);
    for(int y=0;y<uneven.height();++y) for(int x=0;x<uneven.width();++x) {
        const int paper=75+170*x/uneven.width();
        uneven.setPixel(x,y,qRgb(paper,paper,paper));
    }
    {
        QPainter painter(&uneven);
        for(int row=0;row<16;++row)for(int column=0;column<30;++column) {
            const int x=80+column*34, y=80+row*44;
            const int ink=qMax(0,75+170*x/uneven.width()-55);
            painter.fillRect(x,y,18,10,QColor(ink,ink,ink));
        }
    }
    uneven.setDotsPerMeterX(11811);uneven.setDotsPerMeterY(11811);
    const auto tilted=uneven.transformed(QTransform().rotate(5.0),Qt::SmoothTransformation);
    const auto unevenAssessment=ImageProcessor::assess(tilted);
    assert(unevenAssessment && std::abs(unevenAssessment->skewDegrees-5.0)<0.6);
    const auto binary=ImageProcessor::apply(uneven,{.adaptiveBinarization=true});
    assert(binary && qGray(binary->pixel(10,20))==255 && qGray(binary->pixel(1000,20))==255);
    assert(qGray(binary->pixel(82,82))==0);
    assert(binary->dotsPerMeterY()==11811);
    // Confident words calibrate the entire page, including unread strokes
    // outside those boxes. Speckles on the paper should disappear.
    QImage speckled = uneven;
    for (int y = 5; y < 55; y += 7) {
        for (int x = 20; x < 1100; x += 9) {
            const int speck = qGray(uneven.pixel(x, y)) - 25;
            speckled.setPixel(x, y, qRgb(speck, speck, speck));
        }
    }
    const QVector<QRect> boxes{{76,76,28,18}, {110,76,28,18}, {144,76,28,18}};
    const int threshold = ImageProcessor::estimateInkThreshold(speckled, boxes);
    assert(threshold > 0);
    const auto guided = ImageProcessor::apply(speckled, {.adaptiveBinarization=true, .inkThreshold=threshold});
    const auto legacy = ImageProcessor::apply(speckled, {.adaptiveBinarization=true});
    assert(guided && legacy);
    assert(qGray(legacy->pixel(20,5)) == 0 && qGray(guided->pixel(20,5)) == 255);
    assert(qGray(guided->pixel(423,390)) == 0);
    assert(ImageProcessor::estimateInkThreshold(speckled, {}) == 0);
    const auto leveled = ImageProcessor::apply(uneven, {.levelShadows=true});
    assert(leveled && qGray(leveled->pixel(15, 30)) > 220);
    assert(qGray(leveled->pixel(895, 30)) > 235);
    assert(qGray(leveled->pixel(82, 82)) + 55 < qGray(leveled->pixel(82, 70)));

    for (int sign : {-1, 1}) {
        // Generate a curved target with known, independent pixel coordinates.
        QImage curve(800, 600, QImage::Format_RGB32);
        curve.fill(Qt::white);
        for (int x = 20; x < 780; ++x) {
            if (x % 17 < 4) continue;
            const double t = x / 799.;
            const int displacement = qRound(sign * 30 * 4*t*(1-t));
            for (int baseline = 50; baseline <= 550; baseline += 40)
                for (int y = baseline; y < baseline+7; ++y)
                    curve.setPixelColor(x, y+displacement, Qt::black);
        }
        // Symbols on the page boundaries must survive as well.
        curve.setPixelColor(0, 0, Qt::red);
        curve.setPixelColor(400, 599, Qt::blue);
        const auto estimated = ImageProcessor::estimateBendPercent(curve);
        assert(estimated && std::abs(*estimated - sign*5.) < .65);
        const auto flat = ImageProcessor::apply(curve, {.bendPercent=sign*5.});
        assert(flat && flat->size() == QSize(800, 630));
        const int margin = sign > 0 ? 30 : 0;
        assert(flat->pixelColor(0, margin) == Qt::red);
        assert(flat->pixelColor(400, 599 + margin - sign*30) == Qt::blue);
        for (int x : {208, 401, 685})
            assert(flat->pixelColor(x, 132 + margin) == Qt::black);
        const auto residual = ImageProcessor::estimateBendPercent(*flat);
        assert(residual && *residual == 0.);
    }
    assert(!ImageProcessor::apply(clean, {.bendPercent=9}));
    QImage blank(800, 600, QImage::Format_RGB32);
    blank.fill(Qt::white);
    assert(!ImageProcessor::estimateBendPercent(blank));
    const auto rotate=ImageProcessor::apply(uneven,{.quarterTurns=1,.adaptiveBinarization=true});
    assert(rotate && rotate->size()==QSize(900,1200));
    assert(!ImageProcessor::apply(uneven,{.quarterTurns=4}));

    // A printed page: words of letter-sized marks in lines, each line's
    // middle drawn 'drop(x)' lower than its place.
    const auto printed = [](QSize size, auto drop) {
        QImage page(size, QImage::Format_RGB32);
        page.fill(Qt::white);
        QPainter painter(&page);
        for (int line = 0; line < 30; ++line)
            for (int x = 80; x + 10 < size.width() - 80; x += 16) {
                if (x / 16 % 6 == 5) continue;	// between words
                const int y = 90 + line * 44 + qRound(drop(x + 6.));
                painter.fillRect(x, y, 12, 16 + (x / 16 % 3 == 0 ? 6 : 0), Qt::black);
            }
        return page;
    };
    const auto flatPage = printed(QSize(1200, 1500), [](double) { return 0.; });
    const auto curl = [](double x) { return x > 750 ? 36 * std::pow((x - 750) / 370, 2) : 0.; };
    const auto curled = printed(QSize(1200, 1500), curl);

    // The page photographed from aside, on a dark table: found, and drawn
    // square on at its proportions (1200 x 1500).
    QImage photo(1600, 1200, QImage::Format_RGB32);
    photo.fill(QColor(70, 60, 50));
    QTransform shot;
    // a 0.8 x 1.0 page turned 28° and 12° away, before a camera of focal length 1300 pixels
    QPolygonF corners;
    for (const auto &[px, py] : {std::pair{-.4, -.5}, {.4, -.5}, {.4, .5}, {-.4, .5}}) {
        const double a = 28 * M_PI / 180, b = 12 * M_PI / 180;
        const double y1 = py * std::cos(a), z1 = py * std::sin(a);
        const double x2 = px * std::cos(b) + z1 * std::sin(b), z2 = -px * std::sin(b) + z1 * std::cos(b);
        corners << QPointF(800 + 1300 * x2 / (1.55 + z2), 600 + 1300 * y1 / (1.55 + z2));
    }
    assert(QTransform::quadToQuad(QPolygonF(QRectF(0, 0, 1200, 1500)), corners, shot));
    {
        QPainter painter(&photo);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setTransform(shot);
        painter.drawImage(0, 0, flatPage);
    }
    const auto squaring = ImageProcessor::detectPagePerspective(photo);
    assert(squaring);
    const auto toPixels = [](QPointF unit) { return QPointF(unit.x() * 1600, unit.y() * 1200); };
    QPolygonF square;
    for (const auto &c : corners) square << toPixels(squaring->map(QPointF(c.x() / 1600, c.y() / 1200)));
    const double squareWidth = square[1].x() - square[0].x(), squareHeight = square[3].y() - square[0].y();
    assert(std::abs(square[0].x() - square[3].x()) < 8 && std::abs(square[1].x() - square[2].x()) < 8);
    assert(std::abs(square[0].y() - square[1].y()) < 8 && std::abs(square[3].y() - square[2].y()) < 8);
    assert(std::abs(squareWidth / squareHeight - 0.8) < 0.04);
    const auto squared = ImageProcessor::apply(photo, {.perspective = *squaring});
    assert(squared && squared->size() == photo.size());
    // the page's words in their places on it
    const QPointF word = square[0] + QPointF(85 * squareWidth / 1200, 95 * squareHeight / 1500);
    int darkest = 255;	// the corners are found on a copy about 512 pixels long
    for (int dy = -12; dy <= 12; ++dy)
        for (int dx = -12; dx <= 12; ++dx) darkest = std::min(darkest, qGray(squared->pixel(word.toPoint() + QPoint(dx, dy))));
    assert(darkest < 128 && qGray(squared->pixel(word.toPoint() - QPoint(40, 40))) > 200);
    // scans and a page filling the photo stay as they are
    assert(!ImageProcessor::detectPagePerspective(flatPage));
    assert(!ImageProcessor::detectPagePerspective(blank));

    // Lines curved towards the spine: made straight, and the words' places
    // map with them.
    assert(!ImageProcessor::estimateLineWarp(flatPage));
    const auto warp = ImageProcessor::estimateLineWarp(curled);
    assert(warp && warp->operation == QStringLiteral("dewarp-lines") && ImageProcessor::validLineWarp(*warp));
    PreprocessSettings straighten{.lineWarp = *warp};
    const auto straight = ImageProcessor::apply(curled, straighten);
    assert(straight && straight->size() == curled.size());
    for (int line : {3, 15, 26}) {
        const int middle = 90 + line * 44 + 8;
        for (int x : {1029, 1077, 1093}) {	// letters at the right, 20..31 pixels lower before
            assert(qGray(curled.pixel(x, middle)) > 128);
            assert(qGray(straight->pixel(x, middle)) < 128);
        }
    }
    const auto mapping = ImageProcessor::coordinatePipeline(curled.size(), straighten);
    assert(mapping && mapping->validate());
    const QPointF source0(1093, 90 + 15 * 44 + 8 + curl(1093)), straight0(1093, 90 + 15 * 44 + 8);
    const auto mapped = mapping->fromSource(source0);
    assert(mapped && std::hypot(mapped->x() - straight0.x(), mapped->y() - straight0.y()) < 4);
    const auto back = mapping->toSource(straight0);
    assert(back && std::hypot(back->x() - source0.x(), back->y() - source0.y()) < 4);
    core::CoordinateStep broken = *warp;
    broken.displacement.removeLast();
    assert(!ImageProcessor::apply(curled, {.lineWarp = broken}));

    // levelled and black and white: one threshold
    const auto photoPage = ImageProcessor::apply(uneven, {.adaptiveBinarization = true, .levelShadows = true});
    assert(photoPage);
    for (int y = 0; y < photoPage->height(); y += 7)
        for (int x = 0; x < photoPage->width(); x += 7) {
            const int g = qGray(photoPage->pixel(x, y));
            assert(g == 0 || g == 255);
        }
}
