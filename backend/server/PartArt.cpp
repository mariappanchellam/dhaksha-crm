#include "PartArt.h"

#include <QHash>

namespace {

struct Palette { const char *a, *b; };

Palette paletteFor(const QString &category)
{
    static const Palette kPalettes[] = {
        {"#1F6FEB", "#0B3D91"}, {"#F28C28", "#B4530A"}, {"#12A594", "#0B6B60"}, {"#8E4EC6", "#5B2A8C"},
        {"#E5484D", "#9C1F24"}, {"#3E63DD", "#1E3A8A"}, {"#46A758", "#236B33"}, {"#D6409F", "#8A1F66"},
    };
    return kPalettes[qHash(category.toLower()) % (sizeof kPalettes / sizeof kPalettes[0])];
}

// White line-art glyph drawn in a 200x200 box centred on (0,0).
QString glyphFor(const QString &category)
{
    const QString c = category.toLower();
    if (c.contains("prop"))
        return QStringLiteral(
            "<ellipse cx='-42' cy='0' rx='44' ry='13' transform='rotate(-18)'/>"
            "<ellipse cx='42' cy='0' rx='44' ry='13' transform='rotate(-18)'/>"
            "<circle r='12' fill='white'/>");
    if (c.contains("motor"))
        return QStringLiteral(
            "<circle r='52'/><circle r='30'/><circle r='8' fill='white'/>"
            "<path d='M0-52V-30M0 52V30M-52 0H-30M52 0H30M-37-37L-21-21M37 37L21 21M37-37L21-21M-37 37L-21 21'/>");
    if (c.contains("power") || c.contains("batt"))
        return QStringLiteral(
            "<rect x='-62' y='-36' width='116' height='72' rx='10'/><rect x='54' y='-14' width='12' height='28' rx='3' fill='white'/>"
            "<path d='M-8-22L-26 4H-4L-12 24L12-4H-8Z' fill='white' stroke='none'/>");
    if (c.contains("electr"))
        return QStringLiteral(
            "<rect x='-40' y='-40' width='80' height='80' rx='8'/><rect x='-18' y='-18' width='36' height='36' rx='3'/>"
            "<path d='M-24-40V-58M0-40V-58M24-40V-58M-24 40V58M0 40V58M24 40V58M-40-24H-58M-40 0H-58M-40 24H-58M40-24H58M40 0H58M40 24H58'/>");
    if (c.contains("nav") || c.contains("gps"))
        return QStringLiteral(
            "<circle r='50'/><path d='M0-50V-34M0 50V34M-50 0H-34M50 0H34'/>"
            "<path d='M22-22L8 8L-22 22L-8-8Z' fill='white'/>");
    if (c.contains("frame"))
        return QStringLiteral(
            "<path d='M-50-50L50 50M50-50L-50 50'/><rect x='-18' y='-18' width='36' height='36' rx='6' fill='white'/>"
            "<circle cx='-50' cy='-50' r='14'/><circle cx='50' cy='-50' r='14'/><circle cx='-50' cy='50' r='14'/><circle cx='50' cy='50' r='14'/>");
    if (c.contains("spray"))
        return QStringLiteral(
            "<path d='M0-56C26-22 40-4 40 16A40 40 0 0 1-40 16C-40-4-26-22 0-56Z'/>"
            "<path d='M-18 18A20 20 0 0 0 0 38'/>");
    if (c.contains("fasten"))
        return QStringLiteral(
            "<path d='M-22-58H22L34-40H-34Z'/><path d='M-14-40V50L0 62L14 50V-40'/>"
            "<path d='M-14-18L14-8M-14 4L14 14M-14 26L14 36'/>");
    if (c.contains("tool"))
        return QStringLiteral(
            "<path d='M34-58A30 30 0 0 0 4-18L-52 38A14 14 0 0 0-32 58L24 2A30 30 0 0 0 62-30L42-10L22-18L14-38Z'/>");
    if (c.contains("consum"))
        return QStringLiteral(
            "<circle r='50'/><circle r='20'/><path d='M50 0H74V40H30'/>");
    if (c.contains("manual") || c.contains("pack"))
        return QStringLiteral(
            "<path d='M-46-56H30L46-40V56H-46Z'/><path d='M-26-22H26M-26 2H26M-26 26H8'/>");
    if (c.contains("radio") || c.contains("ground") || c.contains("remote") || c.contains("control"))
        return QStringLiteral(
            "<rect x='-60' y='-30' width='120' height='66' rx='16'/><circle cx='-30' cy='4' r='13'/><circle cx='30' cy='4' r='13'/>"
            "<path d='M-34-30L-46-58M34-30L46-58'/>");
    return QStringLiteral(
        "<path d='M0-56L48-28V28L0 56L-48 28V-28Z'/><path d='M-48-28L0 0L48-28M0 0V56'/>");
}

} // namespace

QByteArray partPlaceholderSvg(const QString &category, const QString &partNo)
{
    const Palette p = paletteFor(category);
    const QString svg = QStringLiteral(
        "<svg xmlns='http://www.w3.org/2000/svg' width='480' height='360' viewBox='0 0 480 360'>"
        "<defs><linearGradient id='g' x1='0' y1='0' x2='1' y2='1'>"
        "<stop offset='0' stop-color='%1'/><stop offset='1' stop-color='%2'/></linearGradient></defs>"
        "<rect width='480' height='360' fill='url(#g)'/>"
        "<circle cx='420' cy='40' r='120' fill='white' fill-opacity='0.07'/>"
        "<circle cx='40' cy='340' r='150' fill='white' fill-opacity='0.05'/>"
        "<g transform='translate(240 160)' fill='none' stroke='white' stroke-width='7' stroke-linecap='round' "
        "stroke-linejoin='round'>%3</g>"
        "<text x='240' y='318' font-family='DejaVu Sans, Arial, sans-serif' font-size='22' font-weight='bold' "
        "fill='white' fill-opacity='0.85' text-anchor='middle'>%4</text></svg>")
        .arg(QString::fromLatin1(p.a), QString::fromLatin1(p.b), glyphFor(category), partNo.toHtmlEscaped());
    return svg.toUtf8();
}
