#include "scene.h"
#include <math.h>
#include <stdlib.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>

enum { LEAVES=420, SMOKE=96, TREES=18, FLAGS=12 };
static const float tau=6.2831853f;
static const unsigned int red=0xb12b20, brass=0xf1ae47, tile=0x273347;
static float elapsed;
static GLuint stone, scenery;
static uint32_t seed;

typedef struct {
    Vec3 pos;
    float age, life, size, phase;
} Particle;

static Particle leaves[LEAVES], smoke[SMOKE];

static float random01(void) {
    seed=1664525u*seed+1013904223u;
    return (seed>>8)*(1.f/16777216.f);
}

static void spawn(Particle *p, bool ash, bool initial) {
    p->phase=random01()*tau;
    p->life=ash ? 5+random01()*6 : 7+random01()*9;
    p->age=initial ? random01()*p->life : 0;
    p->size=ash ? .7f+random01() : .047f+.07f*random01();
    if (ash) {
        float side=random01()<.5f ? -1 : 1;
        p->pos=(Vec3){side*(8+random01()*17),.3f,-24+random01()*5};
    } else {
        p->pos=(Vec3){random01()*60-34,7+random01()*9,random01()*52-26};
    }
}

static void color(unsigned int c) {
    glColor3ub(c>>16,(c>>8)&255,c&255);
}

/* One seamless four-course pattern, generated once for paving and masonry. */
static void make_stone(void) {
    static unsigned char texels[256][256];
    for (int y=0;y<256;y++) {
        for (int x=0;x<256;x++) {
            int row=y/64, col=((x+64*(row&1))&255)/128;
            int u=(x+64*(row&1))%128, v=y%64;
            float grain=18*random01()+6*sinf(.18f*x+.31f*y);
            int value=182+(row*17+col*23)%35;
            if (u<2 || v<2) value=69;
            else if (u==2 || v==2) value=228;
            else if (u>125 || v>61) value=132;
            else if (v<24 && u==(int)(33+5*sinf(v*.38f)+v*.6f+row*11)) value=141;
            texels[y][x]=(unsigned char)(value+grain);
        }
    }
    glGenTextures(1,&stone);
    glBindTexture(GL_TEXTURE_2D,stone);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D,0,GL_LUMINANCE,256,256,0,GL_LUMINANCE,
                 GL_UNSIGNED_BYTE,texels);
}

static void box(float x,float y,float z,float w,float h,float d,unsigned int c) {
    static const int faces[6][4]={{4,5,7,6},{1,0,2,3},{5,1,3,7},
                                  {0,4,6,2},{6,7,3,2},{0,1,5,4}};
    static const GLfloat normal[6][3]={{0,0,1},{0,0,-1},{1,0,0},
                                       {-1,0,0},{0,1,0},{0,-1,0}};
    color(c);
    glBegin(GL_QUADS);
    for (int f=0;f<6;f++) {
        glNormal3fv(normal[f]);
        for (int j=0;j<4;j++) {
            int i=faces[f][j];
            glTexCoord2f((j==1 || j==2) ? (f==2 || f==3 ? d:w)/3 : 0,
                         j>=2 ? (f>=4 ? d:h)/3 : 0);
            glVertex3f(x+(i&1 ? .5f:-.5f)*w,y+(i&2 ? .5f:-.5f)*h,
                       z+(i&4 ? .5f:-.5f)*d);
        }
    }
    glEnd();
}

/* Swept eaves: corners rise above the central run of roof tiles. */
static void roof(float y,float radius) {
    glPushMatrix();
    glTranslatef(0,y,0);
    for (int side=0;side<4;side++) {
        glNormal3f(0,1,.65f);
        for (int j=0;j<6;j++) {
            color(j==0 ? brass : (j%2 ? tile:0x36455a));
            glBegin(GL_QUAD_STRIP);
            for (int i=-12;i<=12;i++) {
                float u=i/12.f;
                for (int k=0;k<2;k++) {
                    float t=(j+k)/6.f, r=radius*(1-.95f*t);
                    glVertex3f(r*u,radius*.42f*t*t+.16f*r*u*u*u*u,r);
                }
            }
            glEnd();
        }
        glRotatef(90,0,1,0);
    }
    box(0,.43f*radius,0,.32f,1,.32f,brass);
    glPopMatrix();
}

static void tower(float x,float base,float radius) {
    glPushMatrix();
    glTranslatef(x,base,-29);
    for (int level=0;level<2;level++) {
        float r=radius-level*.88f;
        box(0,.1f,0,2*r,.36f,2*r,tile);
        box(0,1.34f,0,1.65f*r,2.55f,1.65f*r,0x572e2c);
        for (int side=0;side<4;side++) {
            box(0,1.48f,.83f*r,1.54f*r,1.23f,.1f,0x271d26);
            for (int j=-5;j<=5;j++) {
                box(j*.16f*r,1.42f,.87f*r,j%2?.12f:.24f,2.67f,.24f,red);
                box(j*.16f*r,2.52f,.87f*r,.29f,.19f,.29f,brass);
            }
            glRotatef(90,0,1,0);
        }
        roof(2.68f,r+1);
        glTranslatef(0,3.77f,0);
    }
    glPopMatrix();
}

static void fortress(void) {
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D,stone);
    box(0,-.25f,0,112,.5f,112,0xbea9a0);
    box(0,4,-29,110,8,5,0x928b8a);
    box(0,5,-28,14,10,7,0xaba3a0);
    for (int i=-27;i<=27;i++) box(2*i,8.48f,-27,1.17f,1.12f,1,0x968e89);
    for (int s=-1;s<=1;s+=2) {
        box(s*34,3.5f,6,4,7,65,0x908889);
        for (int i=-12;i<19;i++) box(s*32.6f,7.4f,i*2,1,1,1.2f,0x968e89);
    }
    glDisable(GL_TEXTURE_2D);
    for (int s=-1;s<=1;s+=2) {
        tower(s*21,8,4.35f);
        box(s*2.45f,3.9f,-24.32f,4.87f,7.8f,.36f,red);
        box(s*5.22f,4,-24,.68f,8.1f,1,0x76211b);
        for (int i=0;i<8;i++) {
            float x=s*(.32f+.6f*i);
            box(x,3.9f,-24.1f,.553f,7.76f,.12f,i%2?0xbf3223:0xac291e);
            for (int j=0;j<8;j++) box(x,.59f+.93f*j,-23.98f,.145f,.145f,.14f,brass);
        }
        for (int j=0;j<3;j++) box(s*2.46f,.25f+3.6f*j,-24,4.88f,.21f,.15f,tile);
        box(.68f*s,3.76f,-23.84f,.6f,.67f,.19f,brass);
    }
    box(0,8.12f,-24,11.6f,.66f,.96f,red);
    box(0,8.55f,-24,12,.19f,1.14f,brass);
    tower(0,10,6.4f);
    for (int i=0;i<FLAGS;i++) {
        float x=(i%2?1:-1)*(8.4f+3.9f*(i/2));
        box(x,10,-26,.085f,5.4f,.085f,brass);
    }
}

static void crown(float x,float y,float z,float r,unsigned int c) {
    color(c);
    glBegin(GL_TRIANGLE_STRIP);
    for (int j=0;j<=7;j++) {
        float a=tau*j/7;
        float u=cosf(a), v=sinf(a);
        glNormal3f(u,-.6f,v);
        glVertex3f(x+.62f*r*u,y-.55f*r,z+.62f*r*v);
        glNormal3f(u,.35f,v);
        glVertex3f(x+r*u,y,z+r*v);
    }
    glEnd();
    glBegin(GL_TRIANGLE_FAN);
    glNormal3f(0,1,0);
    glVertex3f(x,y+.85f*r,z);
    for (int j=0;j<=7;j++) {
        float a=tau*j/7;
        glNormal3f(cosf(a),1,sinf(a));
        glVertex3f(x+r*cosf(a),y,z+r*sinf(a));
    }
    glEnd();
}

static void grove(void) {
    static const unsigned int maple[]={0xc02a12,0xf84c13,0x99201a,0xe39514,0xffbf26,0xef6210};
    for (int i=0;i<TREES;i++) {
        float x=(i%2?1:-1)*(19+6*sinf(i*2.7f)), z=-19+5.2f*(i/2);
        glPushMatrix();
        glTranslatef(x,0,z);
        float h=.93f+.24f*cosf(i*3.7f);
        glScalef(h,h,h);
        box(0,2.4f,0,.5f,4.8f,.48f,0x532f25);
        for (int j=0;j<7;j++) {
            glRotatef(137,0,1,0);
            glPushMatrix();
            glTranslatef(0,2.2f+j*.39f,0);
            glRotatef(-46,0,0,1);
            box(0,1.18f,0,.22f,2.5f,.21f,0x603628);
            glPopMatrix();
            for (int k=0;k<3;k++) {
                crown(1.2f+.67f*k,4.24f+.37f*j-.24f*k,.55f*(k-1),
                      1.72f-.25f*k,maple[3*((i/2+i)%2)+(k+j)%3]);
            }
            for (int k=0;k<8;k++) {
                float a=k*2.4f+j;
                crown(2.91f+.74f*cosf(a),3.81f+.37f*j+.55f*sinf(a*3),
                      .45f+1.12f*sinf(a),.54f+.18f*cosf(4*a),
                      maple[3*((i/2+i)%2)+(k+j)%3]);
            }
        }
        glPopMatrix();
    }
}

static void banners(void) {
    for (int i=0;i<FLAGS;i++) {
        float x=(i%2?1:-1)*(8.4f+3.9f*(i/2));
        for (int j=0;j<8;j++) {
            glBegin(GL_QUAD_STRIP);
            for (int k=0;k<=16;k++) {
                float u=k/16.f, phase=8*u-4*elapsed+i;
                color(j==0 || j==7 || k==15 || (abs(j-3)+abs(k-8)<3) ? brass:red);
                for (int n=0;n<2;n++) {
                    float v=(j+n)/8.f;
                    glNormal3f(-cosf(phase),0,1);
                    glVertex3f(x+2.69f*u,12.54f-1.9f*v+u*.21f*sinf(phase),
                               -26+.45f*u*sinf(phase+v));
                }
            }
            glEnd();
        }
    }
}

static void sunset(Vec3 eye,float sun_x) {
    static const float heights[]={-9,0,1.8f,4.5f,10,26};
    static const unsigned int sky[]={0xce7256,0xffb05c,0xff8951,0xc84e56,0x613e63,0x322c55};
    glPushMatrix();
    glTranslatef(eye.x,eye.y,eye.z);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    for (int i=0;i<5;i++) {
        glBegin(GL_QUAD_STRIP);
        for (int j=0;j<=64;j++) {
            float a=j*tau/64;
            for (int k=i;k<=i+1;k++) {
                float r=k==5?0:10;
                color(sky[k]);
                glVertex3f(r*cosf(a),heights[k],r*sinf(a));
            }
        }
        glEnd();
    }
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    for (int i=0;i<2;i++) {
        float r=i?.52f:3.1f;
        glBegin(GL_TRIANGLE_FAN);
        glColor4ub(255,252,201,255);
        glVertex3f(sun_x*10,3.31f,-8.4f);
        glColor4ub(255,215,114,i?255:0);
        for (int j=0;j<=60;j++) {
            float a=tau*j/60;
            glVertex3f(sun_x*10+r*cosf(a),3.31f+r*sinf(a),-8.4f);
        }
        glEnd();
    }
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glPopMatrix();
}

/* CPU billboard batches: three vertices per wedge, one draw per pool. */
typedef struct { GLfloat xyz[3]; GLubyte rgba[4]; } Vertex;
static Vertex mist[SMOKE*12*3], foliage[LEAVES*10*3];

static Vertex point(Vec3 center,Vec3 right,Vec3 up,float x,float y,
                    unsigned int c,unsigned char alpha) {
    return (Vertex){{center.x+x*right.x+y*up.x,center.y+x*right.y+y*up.y,
                     center.z+x*right.z+y*up.z},{c>>16,(c>>8)&255,c&255,alpha}};
}

static void batch(Vertex *data,int count) {
    glVertexPointer(3,GL_FLOAT,sizeof(Vertex),data->xyz);
    glColorPointer(4,GL_UNSIGNED_BYTE,sizeof(Vertex),data->rgba);
    glDrawArrays(GL_TRIANGLES,0,count);
}

static void particles(void) {
    GLfloat view[16];
    glGetFloatv(GL_MODELVIEW_MATRIX,view);
    Vec3 right={view[0],view[4],view[8]}, up={view[1],view[5],view[9]};
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisable(GL_LIGHTING);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    int n=0;
    for (int i=0;i<SMOKE;i++) {
        Particle p=smoke[i];
        float t=p.age/p.life, r=p.size*(.45f+2*t);
        Vec3 c=p.pos;
        c.x+=p.age*.65f+sinf(p.phase+p.age);
        c.y+=p.age*.92f;
        Vertex center=point(c,right,up,0,0,0x69545a,92*sinf(.5f*tau*t));
        Vertex prev=point(c,right,up,r,0,0xb39a90,0);
        for (int j=1;j<=12;j++) {
            float a=tau*j/12;
            mist[n++]=center;
            mist[n++]=prev;
            prev=point(c,right,up,r*cosf(a),r*sinf(a),0xb39a90,0);
            mist[n++]=prev;
        }
    }
    batch(mist,n);
    n=0;
    for (int i=0;i<LEAVES;i++) {
        Particle p=leaves[i];
        float t=p.age/p.life, a=p.phase+2*p.age;
        Vec3 c=p.pos;
        c.y*=1-t;
        c.x+=.75f*p.age+1.15f*sinf(a);
        c.z+=.83f*cosf(a*.74f);
        unsigned int tint=i%3 ? 0xe7440e:0xffbc24;
        unsigned char alpha=245*fminf(1,12*fminf(t,1-t));
        Vertex center=point(c,right,up,0,0,0xa62412,alpha);
        Vertex prev=point(c,right,up,p.size*cosf(a),p.size*sinf(a)*cosf(a*.6f),tint,alpha);
        for (int j=1;j<=10;j++) {
            float b=a+j*tau/10, r=j%2?p.size*.42f:p.size;
            foliage[n++]=center;
            foliage[n++]=prev;
            prev=point(c,right,up,r*cosf(b),r*sinf(b)*cosf(a*.6f),tint,alpha);
            foliage[n++]=prev;
        }
    }
    batch(foliage,n);
    glPopClientAttrib();
}

void scene_fortress_init(void) {
    elapsed=0;
    seed=0xadc318u;
    for (int i=0;i<LEAVES;i++) spawn(&leaves[i],false,true);
    for (int i=0;i<SMOKE;i++) spawn(&smoke[i],true,true);
    if (!wglGetCurrentContext()) return;
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    make_stone();
    scenery=glGenLists(2);
    if (scenery) {
        glNewList(scenery,GL_COMPILE);
        fortress();
        glEndList();
        glNewList(scenery+1,GL_COMPILE);
        grove();
        glEndList();
    }
    glPopAttrib();
}

void scene_fortress_update(float dt) {
    if (dt<=0) return;
    elapsed+=dt;
    for (int i=0;i<LEAVES;i++) {
        leaves[i].age+=dt;
        if (leaves[i].age>=leaves[i].life) spawn(&leaves[i],false,false);
    }
    for (int i=0;i<SMOKE;i++) {
        smoke[i].age+=dt;
        if (smoke[i].age>=smoke[i].life) spawn(&smoke[i],true,false);
    }
}

void scene_fortress_render(const CameraState *cam) {
    if (!wglGetCurrentContext()) return;
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_MODELVIEW);
    glDisable(GL_CULL_FACE);
    glDisable(GL_FOG);
    glShadeModel(GL_SMOOTH);
    GLfloat sun[]={-.36f+.045f*sinf(.25f*elapsed),1,-.84f,0};
    sunset(cam->position,sun[0]);
    GLfloat light[]={1,.76f+.06f*sinf(.43f*elapsed),.57f,1};
    const GLfloat ambient[]={.56f,.48f,.56f,1};
    const GLfloat shade[]={.21f,.16f,.2f,1}, black[]={0,0,0,1};
    glEnable(GL_LIGHTING);
    glEnable(GL_NORMALIZE);
    for (int i=1;i<8;i++) glDisable(GL_LIGHT0+i);
    glEnable(GL_LIGHT0);
    glLightfv(GL_LIGHT0,GL_POSITION,sun);
    glLightfv(GL_LIGHT0,GL_DIFFUSE,light);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT,ambient);
    glColorMaterial(GL_FRONT_AND_BACK,GL_AMBIENT_AND_DIFFUSE);
    glEnable(GL_COLOR_MATERIAL);
    glTexEnvi(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_MODULATE);
    if (scenery) glCallList(scenery);
    else fortress();
    banners();
    if (scenery) glCallList(scenery+1);
    else grove();

    /* Flatten the same canopy meshes along the light vector onto the slabs. */
    GLfloat projection[]={1,0,0,0, -sun[0],0,-sun[2],0, 0,0,1,0, 0,.006f,0,1};
    glPushMatrix();
    glMultMatrixf(projection);
    glDisable(GL_COLOR_MATERIAL);
    glDisable(GL_LIGHT0);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT,black);
    glMaterialfv(GL_FRONT_AND_BACK,GL_EMISSION,shade);
    if (scenery) glCallList(scenery+1);
    else grove();
    glPopMatrix();
    particles();
    glPopAttrib();
}

void scene_fortress_shutdown(void) {
    if (wglGetCurrentContext()) {
        if (scenery) glDeleteLists(scenery,2);
        if (stone) glDeleteTextures(1,&stone);
    }
    scenery=stone=0;
}
