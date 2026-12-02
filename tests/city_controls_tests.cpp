#include "../src/city.h"
#include <cmath>
#include <cstdio>

static int checks = 0, failures = 0;
static void Check(bool ok, const char* label) {
    ++checks; if (!ok) ++failures;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
}
int main() {
    City city;
    const D2D1_RECT_F viewport{100, 50, 1300, 850};
    city.boxes.push_back({{-10000,-10000,0,10000,10000,1,0x123456,0},1});
    city.Frame(viewport, NONE, NONE);
    double point[3]{};
    const float x = 1000, y = 450;
    Check(city.HitPoint(x, y, point), "off-centre cursor intersects the controlled city fixture");
    float beforeX = 0, beforeY = 0;
    Check(city.Project(point[0], point[1], point[2], beforeX, beforeY) && std::hypot(beforeX-x, beforeY-y) < 0.1, "pick ray and projection agree before orbit");
    const double oldEye[3]{city.eye[0],city.eye[1],city.eye[2]};
    const double oldYaw = city.yaw, oldPitch = city.pitch;
    city.SetPivot(x, y);
    city.Frame(viewport, NONE, NONE);
    float afterX = 0, afterY = 0;
    city.Project(point[0], point[1], point[2], afterX, afterY);
    const double pixelJump = std::hypot(afterX-beforeX, afterY-beforeY);
    std::printf("orbit-start cursor anchor shift %.6f px\n", pixelJump);
    Check(pixelJump < 0.1, "starting off-centre orbit does not jump the scene under the cursor");
    Check(std::hypot(std::hypot(city.eye[0]-oldEye[0], city.eye[1]-oldEye[1]), city.eye[2]-oldEye[2]) < 0.01, "orbit start preserves camera eye position");
    Check(city.yaw == oldYaw && city.pitch == oldPitch, "orbit start preserves camera orientation");
    const int initialPick = city.Pick(x, y);
    auto anchorError = [&]() -> double {
        float px = 0, py = 0;
        if (!city.Project(point[0], point[1], point[2], px, py)) return 1e9;
        return std::hypot(px-x, py-y);
    };
    city.dragging = true;
    city.Orbit(30, 0);
    city.Frame(viewport, NONE, NONE);
    Check(std::abs(city.pitch-oldPitch) < 1e-12 && std::abs(city.yaw-oldYaw+30*0.0055) < 1e-12, "horizontal orbit rotates only about world up");
    Check(anchorError() < 0.15, "horizontal orbit keeps clicked world point at original cursor pixel");
    const double horizontalYaw = city.yaw;
    city.Orbit(0, 20);
    city.Frame(viewport, NONE, NONE);
    Check(city.yaw == horizontalYaw && city.pitch > oldPitch, "vertical orbit rotates about camera right without changing yaw");
    Check(anchorError() < 0.15, "vertical orbit keeps clicked world point at original cursor pixel");
    Check(std::abs(city.viewProj[8]) < 1e-5, "orbit maintains a level world-up frame without roll");
    Check(city.Pick(x, y) == initialPick, "orbit keeps same controlled building beneath the original cursor");
    city.dragging = false;
    double maxInertiaDrift = 0;
    for (int frame = 0; frame < 180; ++frame) {
        city.Animate(1.0/60);
        city.Frame(viewport, NONE, NONE);
        maxInertiaDrift = std::max(maxInertiaDrift, anchorError());
    }
    std::printf("maximum inertial anchor drift %.6f px\n", maxInertiaDrift);
    Check(maxInertiaDrift < 0.2, "inertia retains the same off-centre orbit anchor");
    city.SetPivot(x, y);
    const double targetBefore[3]{city.tx,city.ty,city.tz};
    city.PanPx(30, 20);
    const double targetAfter[3]{city.tx,city.ty,city.tz};
    for (int frame = 0; frame < 90; ++frame) city.Animate(1.0/60);
    Check(std::hypot(city.tx-targetBefore[0],city.ty-targetBefore[1]) > 1 && city.tx == targetAfter[0] && city.ty == targetAfter[1] && city.tz == targetAfter[2], "pan cancels orbit anchor rather than snapping back during animation");
    city.Frame(viewport, NONE, NONE);
    city.SetPivot(x, y);
    double zoomPoint[3]{}; city.HitPoint(x,y,zoomPoint);
    const double beforeDist = city.dist;
    city.ZoomAt(0.8,x,y);
    for (int frame = 0; frame < 180; ++frame) city.Animate(1.0/60);
    city.Frame(viewport, NONE, NONE);
    float zoomX=0,zoomY=0; city.Project(zoomPoint[0],zoomPoint[1],zoomPoint[2],zoomX,zoomY);
    Check(std::abs(city.dist-beforeDist*0.8) < 0.01 && std::hypot(zoomX-x,zoomY-y) < 0.2, "zoom cancels old anchor and still converges towards cursor point");
    city.SetPivot(x,y);
    city.dragging = true;
    city.Orbit(0,100000);
    Check(city.pitch <= 1.53 && city.pitch >= 0.06, "pitch is bounded above during large drag");
    city.Orbit(0,-100000);
    Check(city.pitch <= 1.53 && city.pitch >= 0.06, "pitch is bounded below during large drag");
    city.dragging = false;
    city.ResetCamera();
    for (int frame = 0; frame < 180; ++frame) city.Animate(1.0/60);
    Check(std::abs(city.tx-City::WORLD/2) < 0.01 && std::abs(city.ty-City::WORLD/2) < 0.01 && std::abs(city.dist-6200) < 0.01, "overview reset cancels old orbit anchor and inertia");
    city.Frame(viewport,NONE,NONE);
    city.SetPivot(x,y);
    city.keyX = 1;
    const double beforeKeyX=city.tx,beforeKeyY=city.ty;
    for (int frame = 0; frame < 30; ++frame) city.Animate(1.0/60);
    city.keyX = 0;
    Check(std::hypot(city.tx-beforeKeyX,city.ty-beforeKeyY) > 1, "keyboard navigation cancels old orbit anchor");
    city.Frame(viewport,NONE,NONE);
    double maxRestartJump=0;
    for (int i=0;i<30;++i) {
        double p[3]{}; const float px=500+(i%5)*80.f,py=400+(i%3)*30.f;
        if(!city.HitPoint(px,py,p))continue;
        float sx=0,sy=0;city.Project(p[0],p[1],p[2],sx,sy);
        city.SetPivot(px,py);city.Frame(viewport,NONE,NONE);
        float nx=0,ny=0;city.Project(p[0],p[1],p[2],nx,ny);
        maxRestartJump=std::max(maxRestartJump,(double)std::hypot(nx-sx,ny-sy));
        city.Orbit(3,-2);city.Frame(viewport,NONE,NONE);
    }
    Check(maxRestartJump < 0.15, "repeated off-centre drag starts never reframe the scene");
    Model flightModel;
    flightModel.names = {L'r',L'f'};
    flightModel.n.resize(2);
    flightModel.n[0] = {NONE,0,1,0,1,NF_LIVE|NF_DIR,NONE,1000,1000,0,1,0};
    flightModel.n[1] = {0,1,0,1,1,NF_LIVE,0,1000,1000,0,1,0};
    flightModel.kids = {1}; flightModel.exts.resize(1);
    City flight;
    flight.Build(flightModel,0); flight.Frame(viewport,NONE,NONE);
    flight.SetPivot(x,y); flight.Orbit(10,10);
    flight.FlyTo(flightModel,1);
    const double flyX=flight.gtx,flyY=flight.gty,flyZ=flight.gtz;
    for(int frame=0;frame<180;++frame)flight.Animate(1.0/60);
    Check(std::hypot(std::hypot(flight.tx-flyX,flight.ty-flyY),flight.tz-flyZ) < 0.01 && flight.velYaw==0 && flight.velPitch==0, "fly-to-file cancels old orbit pivot and inertia");
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
