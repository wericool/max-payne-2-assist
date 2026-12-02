// Native collision shapes and camera target of the Steam RU player character.
namespace MiniPlayer {
// All game hooks use the scale committed on the player's physics tick.
float scale = 1.f;
using GetInt = int(__thiscall*)(void*);
using SetBone = void(__thiscall*)(void*, int, const Matrix*);
SetBone originalBone;
std::array<GetVec, 3> originalCamera;

Vec scaledPoint(Vec p, Vec pivot = {}) {
    return {pivot.x + (p.x-pivot.x)*scale, pivot.y + (p.y-pivot.y)*scale,
            pivot.z + (p.z-pivot.z)*scale};
}

void retainShape(void* shape) { ++field<short>(shape, 6); }
void releaseShape(void* shape) {
    if (--field<short>(shape, 6) == 0) {
        using Destroy = void(__thiscall*)(void*, unsigned);
        vtable<Destroy>(shape, 0)(shape, 1);
    }
}

void* controllerBody(void* owner) {
    void* controller = field<void*>(owner, 0x198);
    void* body = controller ? field<void*>(controller, 0) : nullptr;
    return body && field<void*>(body, 0) == at<void*>(physics, 0xa1874) ? body : nullptr;
}
void* shapeOf(void* body) {
    if (!body) return nullptr;
    void* collidable = vtable<GetPointer>(body, 5)(body);
    return field<void*>(collidable, 0x10);
}
Vec bodyLocal(void* body, Vec point) {
    Matrix world{};
    using World = void(__thiscall*)(void*,Matrix*);
    vtable<World>(body,0x38/4)(body,&world);
    Vec d{point.x-world.row[3].x,point.y-world.row[3].y,point.z-world.row[3].z};
    const auto axis = [&](Vec r) { return d.x*r.x+d.y*r.y+d.z*r.z; };
    return {axis(world.row[0]),axis(world.row[1]),axis(world.row[2])};
}
void refreshBounds(void* body) {
    if (!body || !vtable<GetBool>(body, 0x30/4)(body)) return;
    void* collidable = vtable<GetPointer>(body, 5)(body);
    void* motion = field<void*>(collidable, 0x14);
    using Update = void(__thiscall*)(void*, const void*);
    at<Update>(physics, 0x41d0)(body, static_cast<Byte*>(motion)+0x20);
}

struct Capsule { void* shape{}; Vec a{}, b{}; float radius{}; } capsule;
void reportCapsule(void* body, const char* action) {
    if (!diagnostic) return;
    using Extent = void(__thiscall*)(void*, Vec*, Vec*, float*);
    Vec a{}, b{};
    float radius{};
    at<Extent>(physics, 0x177f0)(body, &a, &b, &radius);
    char msg[150];
    sprintf_s(msg, "Mini %s: capsule height %.3f radius %.3f bottom %.3f\r\n", action,
              std::abs(a.y-b.y)+2*radius, radius, (std::min)(a.y,b.y)-radius);
    log(msg);
}
void restoreCapsule(void* body) {
    if (!capsule.shape) return;
    field<Vec>(capsule.shape,0x10) = capsule.a;
    field<Vec>(capsule.shape,0x20) = capsule.b;
    field<float>(capsule.shape,0xc) = capsule.radius;
    if (shapeOf(body) == capsule.shape) {
        refreshBounds(body);
        reportCapsule(body, "restored");
    }
    releaseShape(capsule.shape);
    capsule = {};
}
void resizeCapsule(void* body) {
    void* shape = shapeOf(body);
    if (shape == capsule.shape) return;
    restoreCapsule(nullptr);
    if (!shape || field<void*>(shape,0) != at<void*>(physics,0xa18dc)) return;
    const auto a = field<Vec>(shape,0x10), b = field<Vec>(shape,0x20);
    const float r = field<float>(shape,0xc);
    if (!(r > 0) || !std::isfinite(r)) return;
    reportCapsule(body, "original");
    retainShape(shape);
    capsule = {shape,a,b,r};
    const Vec foot{(a.x+b.x)*.5f,bodyLocal(body,playerPosition).y,(a.z+b.z)*.5f};
    field<Vec>(shape,0x10) = scaledPoint(a,foot);
    field<Vec>(shape,0x20) = scaledPoint(b,foot);
    field<float>(shape,0xc) = r*scale;
    refreshBounds(body);
    reportCapsule(body, "active");
}

struct Part {
    void* wrapper;
    void* native;
    void* small;
    Matrix pose;
};
std::vector<Part> parts;
void* hitBody;
Vec localFoot{};
bool reportedPose, reportedCamera, reportedRays;

void __fastcall updateBone(void* body, void*, int index, const Matrix* pose) {
    if (body != hitBody || unsigned(index) >= parts.size()) {
        originalBone(body,index,pose);
        return;
    }
    parts[index].pose = *pose;
    Matrix small = *pose;
    small.row[3] = scaledPoint(pose->row[3],localFoot);
    originalBone(body,index,&small);
    if (diagnostic && !reportedPose) {
        log("Mini animated hit geometry updated\r\n");
        reportedPose = true;
    }
}

void restoreParts(void* current) {
    const bool live = current && current == hitBody;
    for (size_t i = 0; i < parts.size(); ++i) {
        auto& p = parts[i];
        auto& child = field<void*>(p.wrapper,0xc);
        if (child == p.small) {
            child = p.native; // transfer the saved reference back to the wrapper
            releaseShape(p.small);
            if (live) originalBone(current,static_cast<int>(i),&p.pose);
        } else {
            releaseShape(p.native);
        }
        releaseShape(p.wrapper);
    }
    if (live && !parts.empty()) refreshBounds(current);
    parts.clear();
    hitBody = nullptr;
}

void* makeHull(void* body, void* geometry) {
    struct GeometryView { Byte header[0x14]; short count, padding; Vec* vertices; };
    const short count = field<short>(geometry,0x14);
    const Vec* vertices = field<const Vec*>(geometry,0x18);
    if (count < 4 || !vertices) return nullptr;
    std::vector<Vec> small(count);
    for (int i=0; i<count; ++i) small[i] = scaledPoint(vertices[i]);
    GeometryView view{{},count,0,small.data()};
    using Make = void*(__thiscall*)(void*,void*);
    // At small scales the engine's face finder rejects fingers and other thin bones.
    // Keep the original face normals and scale the offsets of their planes n.x + d = 0.
    const bool useOriginalPlanes = scale < defaultPlayerPercent / 100.f;
    void* hull = at<Make>(physics,0xf430)(body,useOriginalPlanes ? geometry : &view);
    if (!hull) return nullptr;
    if (useOriginalPlanes) {
        struct Plane { Vec normal; float distance; };
        auto* planes = field<Plane*>(hull,0xd0);
        const int planeCount = field<int>(hull,0xd4);
        if (!planes || planeCount <= 0) { releaseShape(hull); return nullptr; }
        for (int i=0; i<planeCount; ++i) planes[i].distance *= scale;
        // Havok repacks the support vertices and recalculates the local bounding box.
        using SetVertices = void(__thiscall*)(void*,const Vec*,int,int);
        at<SetVertices>(physics,0x34990)(hull,small.data(),sizeof(Vec),count);
    }
    field<void*>(hull,8) = geometry; // native per-bone material and damage metadata
    return hull;
}
// Exercise the actual Havok ray tests on the live animated wrappers without inflicting damage.
void checkHeadRays() {
    if (parts.empty() || reportedRays) return;
    for (const Part& p : parts) {
        void* geometry = field<void*>(p.native,8);
        const char* name = at<const char*(__thiscall*)(void*)>(physics,0x50e0)(geometry);
        if (!name || _stricmp(name,"Bip01 Head")) continue;
        const Vec* vertices = field<const Vec*>(geometry,0x18);
        const int n = field<short>(geometry,0x14);
        Vec center{};
        for (int i=0; i<n; ++i) {
            center.x += vertices[i].x/n;
            center.y += vertices[i].y/n;
            center.z += vertices[i].z/n;
        }
        const Vec oldHead = transform(p.pose,center);
        const Vec miniHead = scaledPoint(oldHead,localFoot);
        if (std::abs(oldHead.y-miniHead.y)<.2f) return;
        const auto ray = [](void* shape, Vec through) {
            struct alignas(16) Hv { float x,y,z,w; };
            struct alignas(16) Result { Hv normal; float fraction; int keys[32]; };
            Hv from{through.x,through.y,through.z-2,0}, to{through.x,through.y,through.z+2,0};
            Result result{};
            result.fraction = 1.f;
            using Cast = bool(__thiscall*)(void*,const Hv*,const Hv*,Result*);
            return vtable<Cast>(shape,6)(shape,&from,&to,&result);
        };
        const bool original = ray(p.native,center);
        const bool above = std::any_of(parts.begin(),parts.end(),
            [&](const Part& part){ return ray(part.wrapper,oldHead); });
        const bool head = ray(p.wrapper,miniHead);
        char msg[144];
        sprintf_s(msg,"Mini Havok rays: original head %d, old height against mini body %d, new head %d; ground %.3f\r\n",
            original,above,head,playerPosition.y);
        log(msg);
        reportedRays = true;
        return;
    }
}
void installParts(void* body) {
    void* list = shapeOf(body);
    if (!list || vtable<GetInt>(list,1)(list) != 0x10) {
        log("Mini player has no compound shooting targets\r\n");
        return;
    }
    const int count = at<GetInt>(physics,0x1090)(body);
    if (count <= 0 || count > 256) return;
    auto wrappers = field<void**>(list,0xc);
    using Local = void(__thiscall*)(void*,Matrix*,int);
    parts.reserve(count);
    for (int i=0; i<count; ++i) {
        void* wrapper = wrappers[i];
        if (!wrapper || field<void*>(wrapper,0) != at<void*>(physics,0xa2240)) break;
        auto& child = field<void*>(wrapper,0xc);
        if (!child || field<void*>(child,0) != at<void*>(physics,0xa21e0)) break;
        void* geometry = field<void*>(child,8);
        void* small = geometry ? makeHull(body,geometry) : nullptr;
        if (!small) break;
        field<float>(small,0xc) = field<float>(child,0xc)*scale;
        Matrix pose{};
        at<Local>(physics,0x1c20)(body,&pose,i);
        retainShape(wrapper);
        parts.push_back({wrapper,child,small,pose});
        child = small;
    }
    if (parts.size() != unsigned(count)) {
        restoreParts(body);
        hitBody = body;
        log("Mini unsupported shooting geometry, restored originals\r\n");
        return;
    }
    for (int i=0; i<count; ++i) updateBone(body,nullptr,i,&parts[i].pose);
    refreshBounds(body);
    if (diagnostic) {
        char msg[80];
        sprintf_s(msg,"Mini collision: %d private scaled hit hulls\r\n",count);
        log(msg);
    }
}
void update(void* player, Vec animatedFeet) {
    resizeCapsule(controllerBody(player));
    void* body = field<void*>(player,0x1a8);
    if (body && field<void*>(body,0) != at<void*>(physics,0xa170c)) body = nullptr;
    const Vec previousFoot = localFoot;
    if (body) localFoot = bodyLocal(body,animatedFeet);
    if (body == hitBody) {
        // The game animated this frame using the previous pivot. Rebase the saved native
        // poses after both feet have arrived, including rolls and shoot-dodges.
        if (std::memcmp(&previousFoot,&localFoot,sizeof(Vec))) {
            for (size_t i=0; i<parts.size(); ++i)
                updateBone(body,nullptr,static_cast<int>(i),&parts[i].pose);
            if (!parts.empty()) refreshBounds(body);
        }
        if (diagnostic) checkHeadRays();
        return;
    }
    restoreParts(nullptr);
    hitBody = body;
    if (body) installParts(body);
}
void reset(void* owner) {
    if (capsule.shape) restoreCapsule(owner ? controllerBody(owner) : nullptr);
    if (hitBody) restoreParts(owner ? field<void*>(owner,0x1a8) : nullptr);
    scale = 1.f;
    reportedCamera = reportedPose = reportedRays = false;
}
template<int I> const Vec* __fastcall cameraPoint(void* target, void*) {
    const Vec* point = originalCamera[I](target);
    if (scale == 1.f || !playerCharacter || !capsule.shape ||
        target != static_cast<Byte*>(playerCharacter)+0xdc) return point;
    // Translate the pivot and both aim points equally so the sight line stays parallel.
    const float height = originalCamera[0](target)->y-playerPosition.y;
    static thread_local Vec adjusted;
    adjusted = *point;
    adjusted.y -= height*(1.f-scale);
    if (diagnostic && !reportedCamera && std::abs(height)>.01f) {
        char msg[96];
        sprintf_s(msg,"Mini camera target height %.3f -> %.3f\r\n",height,height*scale);
        log(msg);
        reportedCamera = true;
    }
    return &adjusted;
}
}
