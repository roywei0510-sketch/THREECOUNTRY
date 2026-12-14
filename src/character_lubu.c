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
static const unsigned int silk = 0xb30e24;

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
    Pose pose = {0, 2, -8, 12, 28, -14, -25, 6, 10, 0};
    float left_knee = pose.knee;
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
