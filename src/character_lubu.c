#include "character.h"
#include <math.h>
#include <stdlib.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>

/* Y up, facing -Z. Local joint angles in degrees, world yaw in radians. */
typedef struct {
    float height, lean, twist, arm, elbow, swing, tilt, stride, knee, flare;
} Pose;

static float wind_time;
static bool shadow_pass;
static const unsigned int iron = 0x242437, gold = 0xf4b442, trim = 0xa86222;
static const unsigned int silk = 0xb30e24, steel = 0xd1e0ea;

static Pose tween(Pose a, Pose b, float t) {
    t = t*t*(3-2*t);
#define MIX(f) a.f += (b.f-a.f)*t
    MIX(height); MIX(lean); MIX(twist); MIX(arm); MIX(elbow);
    MIX(swing); MIX(tilt); MIX(stride); MIX(knee); MIX(flare);
#undef MIX
    return a;
}

static Pose sample_pose(const PlayerState *p) {
    static const Pose rest = {0, 2, -8, 12, 28, -14, -25, 6, 10, 0};
    static const Pose run[] = {
        {-.05f,16,-16,-24,55,-12,-58, 42,18,1},
        { .04f,12,  0,  8,52,  0,-50,  0,48,1},
        {-.05f,16, 16, 40,42, 12,-45,-42,70,1},
        { .04f,12,  0,  8,52,  0,-50,  0,12,1},
        {-.05f,16,-16,-24,55,-12,-58, 42,18,1}
    };
    /* Wind-up, contact, follow-through. Endpoints share the neutral stance. */
    static const struct { float seconds; Pose keys[3]; } attacks[] = {
        {.46f, {{-.09f, 6,-55,-34,55,-44,-65,22,29,.5f},
                {-.04f,18, 16, 67,14,  3,-88,33,36,1},
                {-.08f,12, 49, 38,35, 62,-74,23,25,.7f}}},
        {.52f, {{-.11f,14, 46, 32,50, 60,-110,24,37,.6f},
                {-.03f, 8,-14, 72,10, -5, -80,34,30,1},
                { .02f,-7,-56, 48,44,-55, -35,18,21,.8f}}},
        {.68f, {{ .08f,-18,-36,132,26,-14,  35,12,10,.5f},
                {-.16f, 32, 20, 60,10,  0,-114,42,48,1},
                {-.19f, 30, 28, 34,22, 12,-120,36,54,.8f}}},
        {1.5f, {{-.22f, 24,-62,-35,56,-60,-78,30,66,.8f},
                { .84f,-14,122,136,22, 20, 14,43,62,1.5f},
                {-.21f, 34,360, 52,14,  0,-121,38,62,1.4f}}}
    };
    float t = fmaxf(0, p->action_timer);
    if (p->action == PLAYER_RUN) {
        float frame = fmodf(t*7.5f, 4);
        int i = (int)frame;
        return tween(run[i], run[i+1], frame-i);
    }
    if (p->action >= PLAYER_ATTACK_1 && p->action <= PLAYER_ULTIMATE_INFERNO) {
        int index = p->action - PLAYER_ATTACK_1;
        const Pose *k = attacks[index].keys;
        t /= attacks[index].seconds;
        if (t < .28f) return tween(rest,k[0],t/.28f);
        if (t < .52f) return tween(k[0],k[1],(t-.28f)/.24f);
        if (t < .74f) return tween(k[1],k[2],(t-.52f)/.22f);
        Pose end = rest;
        if (p->action == PLAYER_ULTIMATE_INFERNO) end.twist += 360;
        return tween(k[2],end,fminf(1,(t-.74f)/.26f));
    }
    Pose breath = rest;
    breath.height = .024f;
    breath.lean = -1;
    breath.elbow += 6;
    return tween(rest,breath,.5f-.5f*cosf(t*2.7f));
}

static void pigment(unsigned int rgb) {
    if (shadow_pass) return;
    glColor3ub(rgb >> 16, (rgb >> 8) & 255, rgb & 255);
}

/* Faceted tapered elliptical sections; bottom at y, top at y+h. */
static void plate(float y, float h, float x, float z, float taper, unsigned int color) {
    static const float ring[][2] = {
        {1,0},{.707f,.707f},{0,1},{-.707f,.707f},{-1,0},
        {-.707f,-.707f},{0,-1},{.707f,-.707f},{1,0}
    };
    pigment(color);
    glBegin(GL_QUAD_STRIP);
    for (int i=0;i<=8;i++) {
        float a=ring[i][0], b=ring[i][1];
        glNormal3f(a/x,(1-taper)/h,b/z);
        glVertex3f(a*x,y,b*z);
        glVertex3f(a*x*taper,y+h,b*z*taper);
    }
    glEnd();
    for (int top=0;top<2;top++) {
        float r=top?taper:1;
        glNormal3f(0,top?1:-1,0);
        glBegin(GL_POLYGON);
        for (int j=0;j<8;j++) {
            int i=top?7-j:j;
            glVertex3f(x*r*ring[i][0],y+top*h,z*r*ring[i][1]);
        }
        glEnd();
    }
}

static void halberd(void) {
    plate(-1.02f,2.28f,.026f,.026f,1,iron);
    for (int i=0;i<7;i++) plate(-.98f+i*.34f,.052f,.032f,.032f,1,gold);
    plate(1.06f,.25f,.078f,.078f,.38f,silk);
    plate(1.28f,.13f,.058f,.058f,1.5f,gold);
    plate(1.41f,.47f,.088f,.045f,0,steel);
    for (int s=-1;s<=1;s+=2) {
        glPushMatrix();
        glRotatef(s>0 ? 0:180,0,1,0);
        glNormal3f(0,0,1);
        pigment(gold);
        glBegin(GL_TRIANGLES);
        glVertex3f(0,1.32f,0); glVertex3f(.17f,1.39f,0); glVertex3f(0,1.46f,0);
        glEnd();
        pigment(steel);
        glBegin(GL_QUAD_STRIP);
        for (int j=-6;j<=6;j++) {
            float u=j/6.f, y=1.4f+.27f*u;
            glVertex3f(.24f-.16f*u*u,y,0);
            glVertex3f(.14f-.06f*u*u,y,0);
        }
        glEnd();
        glPopMatrix();
    }
}

static void cape(float flare) {
    for (int j=0;j<16;j++) {
        glBegin(GL_QUAD_STRIP);
        for (int i=-10;i<=10;i++) {
            float u=i*.1f;
            for (int k=0;k<2;k++) {
                float v=(j+k)/16.f;
                float wave=sinf(5*wind_time-7*v+u);
                float fold=cosf(13*u+wave);
                pigment(j==14 || abs(i)==9 ? gold : (fold>0 ? 0xe31c2c : silk));
                glNormal3f(.55f*sinf(13*u+wave),.2f+flare,1);
                glVertex3f(u*(.31f+.28f*v)+.15f*v*wave,
                           .57f-v*(1.33f-.36f*flare)+v*v*(.09f*wave+.08f*u*u),
                           .269f+v*(.37f+.74f*flare+.09f*wave)+.048f*fold);
            }
        }
        glEnd();
    }
}

static void helmet(float flare) {
    plate(0,.32f,.153f,.157f,.94f,0xcd895d);
    plate(.22f,.16f,.207f,.21f,.68f,iron);
    plate(.2f,.045f,.216f,.22f,.97f,gold);
    plate(.38f,.14f,.141f,.145f,0,gold);
    for (int s=-1;s<=1;s+=2) {
        glPushMatrix();
        glTranslatef(.148f*s,0,0);
        plate(-.035f,.25f,.05f,.16f,1,iron);
        glTranslatef(-.09f*s,.155f,-.145f);
        plate(0,.023f,.049f,.019f,1,iron);
        glPopMatrix();
        glBegin(GL_QUAD_STRIP);
        for (int j=0;j<=28;j++) {
            float u=j/28.f, a=u*3.65f;
            float w=.044f*(1-u*u);
            float x=s*(.078f+.34f*u)+.09f*u*sinf(6*wind_time-4*u);
            float y=.4f+.51f*sinf(a)-u*u*(.18f+.23f*flare);
            float z=.47f*(1-cosf(a))+.12f*u*sinf(5*wind_time+2*s-6*u);
            pigment(j<4 || j%5==0 ? gold : 0xe02937);
            glNormal3f(0,sinf(a),-cosf(a));
            glVertex3f(x-w,y,z); glVertex3f(x+w,y,z);
        }
        glEnd();
    }
}

static void rig(Pose p, float left_knee) {
    glTranslatef(0,1.01f+p.height,0);
    for (int s=-1;s<=1;s+=2) {
        glPushMatrix();
        glTranslatef(.17f*s,0,0);
        glRotatef(s*9,0,0,1);
        float knee=s<0 ? left_knee:p.knee;
        glRotatef(s*p.stride+knee*.5f,1,0,0);
        plate(-.46f,.46f,.112f,.126f,1.28f,iron);
        glTranslatef(0,-.46f,0);
        glRotatef(-knee,1,0,0);
        plate(-.45f,.46f,.086f,.1f,1.34f,iron);
        plate(-.08f,.09f,.129f,.15f,.95f,gold);
        glTranslatef(0,-.54f,-.048f);
        plate(0,.14f,.11f,.19f,.82f,iron);
        plate(0,.028f,.112f,.192f,1,trim);
        glPopMatrix();
    }
    glRotatef(p.twist,0,1,0);
    glRotatef(-p.lean,1,0,0);
    for (int i=0;i<3;i++) {
        float y=-.31f+.105f*i, r=.421f-.032f*i;
        plate(y,.15f,r,.26f,.86f,iron);
        plate(y,.019f,r+.005f,.265f,1,trim);
    }
    plate(.01f,.11f,.317f,.22f,1,gold);
    for (int i=0;i<5;i++) {
        float y=.12f+i*.096f, r=.29f+.023f*i;
        plate(y,.116f,r,.211f,1.09f,iron);
        plate(y,.017f,r+.004f,.219f,1,gold);
    }
    plate(.59f,.1f,.25f,.23f,.84f,silk);
    cape(p.flare);
    glPushMatrix();
    glTranslatef(0,.628f,0);
    glRotatef(p.lean*.6f,1,0,0);
    glRotatef(-28*sinf(p.twist*.0174533f),0,1,0);
    helmet(p.flare);
    glPopMatrix();
    for (int s=-1;s<=1;s+=2) {
        glPushMatrix();
        glTranslatef(.456f*s,.54f,0);
        float arm=s>0?p.arm:24-p.arm*.56f;
        float elbow=s>0?p.elbow:43;
        glRotatef(arm,1,0,0);
        plate(-.346f,.35f,.094f,.104f,1.25f,iron);
        for (int i=0;i<3;i++) {
            float y=-.14f+i*.08f;
            plate(y,.114f,.19f,.204f,.81f,iron);
            plate(y,.025f,.194f,.208f,1,gold);
        }
        glTranslatef(0,-.34f,0);
        glRotatef(elbow,1,0,0);
        plate(-.297f,.3f,.076f,.078f,1.4f,trim);
        plate(-.271f,.225f,.082f,.087f,1.25f,iron);
        glTranslatef(0,-.34f,0);
        plate(-.08f,.16f,.087f,.09f,1,gold);
        if (s>0) {
            glRotatef(-arm-elbow+p.lean,1,0,0);
            glRotatef(p.swing,0,1,0);
            glRotatef(p.tilt,1,0,0);
            halberd();
        }
        glPopMatrix();
    }
}

void character_lubu_init(PlayerState *player) {
    wind_time = 0;
    player->position = (Vec3){0.0f, 0.0f, 0.0f};
    player->velocity = (Vec3){0.0f, 0.0f, 0.0f};
    player->yaw = 0.0f;
    player->hp = 1000.0f;
    player->max_hp = 1000.0f;
    player->ult_charge = 100.0f;
    player->action = PLAYER_IDLE;
    player->action_timer = 0.0f;
    player->combo_step = 0;
}

void character_lubu_update(PlayerState *player, float dt) {
    if (dt <= 0) return;
    wind_time += dt;
    /* Combat selects the action and resets its elapsed seconds on entry. */
    player->action_timer += dt;
}

void character_lubu_render(const PlayerState *player) {
    if (!wglGetCurrentContext()) return;
    Pose pose = sample_pose(player);
    float left_knee = pose.knee;
    if (player->action == PLAYER_RUN) {
        PlayerState opposite = *player;
        opposite.action_timer += 2.f/7.5f;
        left_knee = sample_pose(&opposite).knee;
    }
    GLfloat sun[] = {-.36f+.045f*sinf(.25f*wind_time),1,-.84f,0};
    const GLfloat warm[] = {1,.79f,.55f,1}, fill[] = {.53f,.51f,.62f,1};
    GLfloat shadow[] = {1,0,0,0, -sun[0],0,-sun[2],0, 0,0,1,0, 0,0,0,1};
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_MODELVIEW);
    glDisable(GL_CULL_FACE);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glPushMatrix();
    glTranslatef(player->position.x,0,player->position.z);
    glPushMatrix();
    glTranslatef(0,.009f,0);
    glMultMatrixf(shadow);
    glTranslatef(0,player->position.y,0);
    glRotatef(player->yaw*57.29578f,0,1,0);
    glDisable(GL_LIGHTING);
    glColor3ub(46,35,44);
    shadow_pass = true;
    rig(pose,left_knee);
    shadow_pass = false;
    glPopMatrix();
    glPopMatrix();

    glEnable(GL_LIGHTING);
    for (int i=0;i<8;i++) glDisable(GL_LIGHT0+i);
    const GLfloat black[] = {0,0,0,1};
    glMaterialfv(GL_FRONT_AND_BACK,GL_EMISSION,black);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT,fill);
    glEnable(GL_LIGHT0);
    glLightfv(GL_LIGHT0,GL_POSITION,sun);
    glLightfv(GL_LIGHT0,GL_DIFFUSE,warm);
    glEnable(GL_NORMALIZE);
    glColorMaterial(GL_FRONT_AND_BACK,GL_AMBIENT_AND_DIFFUSE);
    glEnable(GL_COLOR_MATERIAL);
    glPushMatrix();
    glTranslatef(player->position.x,player->position.y,player->position.z);
    glRotatef(player->yaw*57.29578f,0,1,0);
    rig(pose,left_knee);
    glPopMatrix();
    glPopAttrib();
}
