// NameTags.cpp - see NameTags.h.
#include "NameTags.h"
#include "Camera.h"
#include "Globals.h"
#include "Model.h"
#include "Player.h"
#include "Renderer.h"
#include "Util.h"
#include "World.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

extern float eden_fov_degrees;   // Settings.cpp: the vertical FOV setting

namespace NameTags {

// From the same (eye, target) and vertical FOV the scene's gluLookAt + perspective use. The basis is gluLookAt's:
// side = forward x up, up' = side x forward. MP.12 had side = up x forward, which flipped both axes and mirrored every
// tag through the screen centre (right at the centre, so it hid there).
// FT.11: GLW's kit takes the engine's POINT space and multiplies by its own 2x-UI factor itself, so this must not: MP.12
// passed SCREEN * kitScale() here, which drew every tag at twice its distance from the bottom-left corner (IS_IPAD is
// true on every port target, desktop included).
bool point(Vector p, float* sx, float* sy, float* depth, float range) {
    World* w = World::getWorld;
    if (!w || !w->cam) return false;
    Vector eye, at;
    w->cam->viewPoints(&eye, &at);
    Vector f = MakeVector(at.x - eye.x, at.y - eye.y, at.z - eye.z);
    const float fl = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
    if (fl < 1e-4f) return false;
    f.x /= fl; f.y /= fl; f.z /= fl;
    Vector r = MakeVector(-f.z, 0, f.x);   // f x up(0,1,0)
    const float rl = std::sqrt(r.x * r.x + r.z * r.z);
    if (rl < 1e-4f) return false;   // looking straight up or down
    r.x /= rl; r.z /= rl;
    const Vector u = MakeVector(r.y * f.z - r.z * f.y, r.z * f.x - r.x * f.z, r.x * f.y - r.y * f.x);   // r x f
    const float th = std::tan((eden_fov_degrees > 0.0f ? eden_fov_degrees : 80.0f) * (float)M_PI / 360.0f);
    const Vector d = MakeVector(p.x - eye.x, p.y - eye.y, p.z - eye.z);
    const float zc = d.x * f.x + d.y * f.y + d.z * f.z;
    if (zc < 0.5f || zc > range) return false;
    const float nx = (d.x * r.x + d.y * r.y + d.z * r.z) / (zc * th * P_ASPECT_RATIO);
    const float ny = (d.x * u.x + d.y * u.y + d.z * u.z) / (zc * th);
    if (std::fabs(nx) > 1.1f || std::fabs(ny) > 1.1f) return false;
    *sx = (nx * 0.5f + 0.5f) * SCREEN_WIDTH;
    *sy = (ny * 0.5f + 0.5f) * SCREEN_HEIGHT;
    *depth = zc;
    return true;
}

// GLWidgets.cpp's uiScale; the ortho is ChatFeed's: SCREEN * the same factor, so a point lands at the same fraction of
// the screen.
float kitScale() { return IS_IPAD ? SCALE_WIDTH : 1.0f; }

void begin() {
    const float us = kitScale();
    // G.5b-4: R::begin2D is that ortho with an identity modelview. The tags draw through GLW::fill and Texture2D (both
    // R::), whose quads take blend and colour from the pen (G.5b-7).
    R::begin2D(SCREEN_WIDTH * us, SCREEN_HEIGHT * us, 1.0f);
    Pen::blend(true);
    Pen::blendFunc(R::B_ALPHA);
}

void draw(const GLW::Label& name, float sx, float sy, float depth) {
    const float tw = name.width(), lh = name.lineHeight(), pad = GLW::du(5);
    const float a = depth > RANGE * 0.7f ? 0.55f : 0.85f;
    GLW::fill(sx - tw * 0.5f - pad, sy - lh * 0.5f - pad * 0.5f, tw + 2 * pad, lh + pad, GLW::Color{0.17f, 0.17f, 0.17f, a});
    name.drawCentered(sx, sy + lh * 0.5f, GLW::kWhite);
}

void end() {
    Pen::color(1.0f, 1.0f, 1.0f, 1.0f);
    R::end2D();
}

void renderCreatures() {
    if (!CreatureLabelCount() || !CREATURES_ON) return;
    struct Tag { float sx, sy, depth; const char* text; };
    static std::vector<Tag> tags;
    tags.clear();
    for (int s = 0, n = CreatureSlots(); s < n; ++s) {
        const char* text = CreatureLabel(s);
        Vector lo, hi;
        if (!text || !CreatureBounds(s, &lo, &hi)) continue;
        Tag t;
        t.text = text;
        if (point(MakeVector((lo.x + hi.x) * 0.5f, hi.y + 0.5f, (lo.z + hi.z) * 0.5f), &t.sx, &t.sy, &t.depth)) tags.push_back(t);
    }
    if (tags.empty()) return;
    std::sort(tags.begin(), tags.end(), [](const Tag& a, const Tag& b) { return a.depth < b.depth; });
    if ((int)tags.size() > LABELS_SHOWN) tags.resize(LABELS_SHOWN);
    // One rastered label a name, whoever wears it; dropped when the size changes or a script keeps renaming.
    static std::unordered_map<std::string, std::unique_ptr<GLW::Label> > labels;
    static float labelPt = 0;
    const float pt = GLW::textPt(18, GLW::FACE_DISPLAY);
    if (pt != labelPt || labels.size() > 2 * LABELS_SHOWN) { labels.clear(); labelPt = pt; }
    begin();
    for (size_t i = tags.size(); i-- > 0;) {   // farthest first: the near one is on top
        std::unique_ptr<GLW::Label>& l = labels[tags[i].text];
        if (!l) { l.reset(new GLW::Label()); l->set(tags[i].text, pt, UITextAlignmentCenter, 0, GLW::FACE_DISPLAY); }
        draw(*l, tags[i].sx, tags[i].sy, tags[i].depth);
    }
    end();
}

}
