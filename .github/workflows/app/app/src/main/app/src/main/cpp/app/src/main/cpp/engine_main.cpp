#include <jni.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <cmath>
#include <vector>
#include <cstring>

#define LOGI(...) ((void)__android_log_print(ANDROID_LOG_INFO, "Ultra3DEngine", __VA_ARGS__))
#define LOGE(...) ((void)__android_log_print(ANDROID_LOG_ERROR, "Ultra3DEngine", __VA_ARGS__))

// --- PBR VERTEX SHADER ---
const char* PBR_VERTEX_SHADER = R"(#version 300 es
precision highp float;

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aTexCoords;

out vec3 WorldPos;
out vec3 Normal;
out vec2 TexCoords;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;

void main() {
    TexCoords = aTexCoords;
    WorldPos = vec3(model * vec4(aPos, 1.0));
    Normal = mat3(model) * aNormal;
    gl_Position = projection * view * vec4(WorldPos, 1.0);
}
)";

// --- PBR FRAGMENT SHADER (Cook-Torrance BRDF + ACES Tone Mapping) ---
const char* PBR_FRAGMENT_SHADER = R"(#version 300 es
precision highp float;

out vec4 FragColor;
in vec3 WorldPos;
in vec3 Normal;
in vec2 TexCoords;

uniform vec3 camPos;
uniform vec3 lightPositions[2];
uniform vec3 lightColors[2];
uniform float time;

const float PI = 3.14159265359;

// Prosedürel Mikro Yüzey Detayı (Metalik / Pürüzlülük / Albedo)
void getMaterialProperties(vec2 uv, vec3 pos, out vec3 albedo, out float metallic, out float roughness, out float ao) {
    float pattern = sin(uv.x * 25.0) * sin(uv.y * 25.0);
    float micro = fract(sin(dot(uv * 120.0, vec2(12.9898, 78.233))) * 43758.5453);
    
    // Altın ve Karbon-Titanyum alaşım geçişi
    float mask = smoothstep(-0.2, 0.2, sin(pos.y * 3.0 + time));
    albedo = mix(vec3(0.85, 0.65, 0.25), vec3(0.12, 0.14, 0.18), mask);
    metallic = mix(0.95, 0.85, mask);
    roughness = clamp(0.18 + pattern * 0.08 + micro * 0.04, 0.08, 0.9);
    ao = 1.0 - (0.15 * max(0.0, -pattern));
}

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;
    return a2 / max(denom, 0.0000001);
}

float GeometrySchlickGGX(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return GeometrySchlickGGX(NdotV, roughness) * GeometrySchlickGGX(NdotL, roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// ACES Filmic Tone Mapping (Sinematik Gerçekçilik)
vec3 ACESFilm(vec3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 albedo;
    float metallic, roughness, ao;
    getMaterialProperties(TexCoords, WorldPos, albedo, metallic, roughness, ao);

    vec3 N = normalize(Normal);
    vec3 V = normalize(camPos - WorldPos);

    vec3 F0 = vec3(0.04);
    F0 = mix(F0, albedo, metallic);

    vec3 Lo = vec3(0.0);
    for(int i = 0; i < 2; ++i) {
        vec3 L = normalize(lightPositions[i] - WorldPos);
        vec3 H = normalize(V + L);
        float distance = length(lightPositions[i] - WorldPos);
        float attenuation = 1.0 / (distance * distance);
        vec3 radiance = lightColors[i] * attenuation;

        float NDF = DistributionGGX(N, H, roughness);
        float G = GeometrySmith(N, V, L, roughness);
        vec3 F = fresnelSchlick(max(dot(H, V), 0.0), F0);

        vec3 numerator = NDF * G * F;
        float denominator = 4.0 * max(dot(N, V), 0.0) * max(dot(N, L), 0.0) + 0.0001;
        vec3 specular = numerator / denominator;

        vec3 kS = F;
        vec3 kD = vec3(1.0) - kS;
        kD *= 1.0 - metallic;

        float NdotL = max(dot(N, L), 0.0);
        Lo += (kD * albedo / PI + specular) * radiance * NdotL;
    }

    // Stüdyo Ortam Yansıması (IBL Yaklaşımı)
    vec3 R = reflect(-V, N);
    vec3 envColor = mix(vec3(0.08, 0.10, 0.14), vec3(0.45, 0.55, 0.70), R.y * 0.5 + 0.5);
    vec3 ambient = (vec3(0.04) * albedo + envColor * fresnelSchlick(max(dot(N, V), 0.0), F0) * (1.0 - roughness)) * ao;

    vec3 color = ambient + Lo;
    color = ACESFilm(color);
    color = pow(color, vec3(1.0 / 2.2)); // Gamma Correction

    FragColor = vec4(color, 1.0);
}
)";

// --- MATEMATİK KÜTÜPHANESİ (Mat4) ---
struct Mat4 {
    float m[16];
    static Mat4 identity() {
        Mat4 res{};
        res.m[0] = res.m[5] = res.m[10] = res.m[15] = 1.0f;
        return res;
    }
    static Mat4 perspective(float fovRad, float aspect, float nearZ, float farZ) {
        Mat4 res{};
        float tanHalfFov = tanf(fovRad / 2.0f);
        res.m[0] = 1.0f / (aspect * tanHalfFov);
        res.m[5] = 1.0f / tanHalfFov;
        res.m[10] = -(farZ + nearZ) / (farZ - nearZ);
        res.m[11] = -1.0f;
        res.m[14] = -(2.0f * farZ * nearZ) / (farZ - nearZ);
        return res;
    }
    static Mat4 lookAt(float ex, float ey, float ez, float cx, float cy, float cz) {
        float fx = cx - ex, fy = cy - ey, fz = cz - ez;
        float fLen = sqrtf(fx*fx + fy*fy + fz*fz);
        fx /= fLen; fy /= fLen; fz /= fLen;

        float ux = 0.0f, uy = 1.0f, uz = 0.0f;
        float sx = fy * uz - fz * uy;
        float sy = fz * ux - fx * uz;
        float sz = fx * uy - fy * ux;
        float sLen = sqrtf(sx*sx + sy*sy + sz*sz);
        sx /= sLen; sy /= sLen; sz /= sLen;

        ux = sy * fz - sz * fy;
        uy = sz * fx - sx * fz;
        uz = sx * fy - sy * fx;

        Mat4 res = identity();
        res.m[0] = sx;  res.m[4] = sy;  res.m[8]  = sz;
        res.m[1] = ux;  res.m[5] = uy;  res.m[9]  = uz;
        res.m[2] = -fx; res.m[6] = -fy; res.m[10] = -fz;
        res.m[12] = -(sx*ex + sy*ey + sz*ez);
        res.m[13] = -(ux*ex + uy*ey + uz*ez);
        res.m[14] =  (fx*ex + fy*ey + fz*ez);
        return res;
    }
    static Mat4 rotateY(float angle) {
        Mat4 res = identity();
        float c = cosf(angle), s = sinf(angle);
        res.m[0] = c;  res.m[8] = s;
        res.m[2] = -s; res.m[10] = c;
        return res;
    }
};

// --- MOTOR DURUMU ---
struct EngineState {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    int width = 0, height = 0;

    GLuint shaderProgram = 0;
    GLuint vao = 0, vbo = 0, ebo = 0;
    GLsizei indexCount = 0;

    float time = 0.0f;
    float camYaw = 0.0f;
    float camPitch = 0.3f;
    float lastTouchX = 0.0f, lastTouchY = 0.0f;
    bool touching = false;
};

GLuint compileShader(GLenum type, const char* src) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, 512, nullptr, log);
        LOGE("Shader Hatası: %s", log);
    }
    return shader;
}

void createHighPolySphere(EngineState* engine) {
    std::vector<float> vertices;
    std::vector<unsigned int> indices;
    const unsigned int X_SEGMENTS = 96;
    const unsigned int Y_SEGMENTS = 96;

    for (unsigned int y = 0; y <= Y_SEGMENTS; ++y) {
        for (unsigned int x = 0; x <= X_SEGMENTS; ++x) {
            float xSegment = (float)x / (float)X_SEGMENTS;
            float ySegment = (float)y / (float)Y_SEGMENTS;
            float xPos = cosf(xSegment * 2.0f * M_PI) * sinf(ySegment * M_PI);
            float yPos = cosf(ySegment * M_PI);
            float zPos = sinf(xSegment * 2.0f * M_PI) * sinf(ySegment * M_PI);

            vertices.push_back(xPos);
            vertices.push_back(yPos);
            vertices.push_back(zPos);
            vertices.push_back(xPos);
            vertices.push_back(yPos);
            vertices.push_back(zPos);
            vertices.push_back(xSegment);
            vertices.push_back(ySegment);
        }
    }

    for (unsigned int y = 0; y < Y_SEGMENTS; ++y) {
        for (unsigned int x = 0; x < X_SEGMENTS; ++x) {
            indices.push_back((y + 1) * (X_SEGMENTS + 1) + x);
            indices.push_back(y * (X_SEGMENTS + 1) + x);
            indices.push_back(y * (X_SEGMENTS + 1) + x + 1);

            indices.push_back((y + 1) * (X_SEGMENTS + 1) + x);
            indices.push_back(y * (X_SEGMENTS + 1) + x + 1);
            indices.push_back((y + 1) * (X_SEGMENTS + 1) + x + 1);
        }
    }

    engine->indexCount = (GLsizei)indices.size();

    glGenVertexArrays(1, &engine->vao);
    glGenBuffers(1, &engine->vbo);
    glGenBuffers(1, &engine->ebo);

    glBindVertexArray(engine->vao);
    glBindBuffer(GL_ARRAY_BUFFER, engine->vbo);
    glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(float), vertices.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, engine->ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(unsigned int), indices.data(), GL_STATIC_DRAW);

    GLsizei stride = 8 * sizeof(float);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void*)(6 * sizeof(float)));
}

void initGraphics(android_app* app, EngineState* engine) {
    engine->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(engine->display, nullptr, nullptr);

    const EGLint attribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_BLUE_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_RED_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_SAMPLES, 4, // 4x MSAA Anti-Aliasing
        EGL_NONE
    };

    EGLConfig config;
    EGLint numConfigs;
    eglChooseConfig(engine->display, attribs, &config, 1, &numConfigs);

    const EGLint contextAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    engine->context = eglCreateContext(engine->display, config, EGL_NO_CONTEXT, contextAttribs);
    engine->surface = eglCreateWindowSurface(engine->display, config, app->window, nullptr);
    eglMakeCurrent(engine->display, engine->surface, engine->surface, engine->context);

    eglQuerySurface(engine->display, engine->surface, EGL_WIDTH, &engine->width);
    eglQuerySurface(engine->display, engine->surface, EGL_HEIGHT, &engine->height);

    glEnable(GL_DEPTH_TEST);
    glViewport(0, 0, engine->width, engine->height);

    GLuint vs = compileShader(GL_VERTEX_SHADER, PBR_VERTEX_SHADER);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, PBR_FRAGMENT_SHADER);
    engine->shaderProgram = glCreateProgram();
    glAttachShader(engine->shaderProgram, vs);
    glAttachShader(engine->shaderProgram, fs);
    glLinkProgram(engine->shaderProgram);

    createHighPolySphere(engine);
    LOGI("Ultra 3D PBR Motoru Başlatıldı: %dx%d", engine->width, engine->height);
}

void renderFrame(EngineState* engine) {
    if (engine->display == EGL_NO_DISPLAY) return;

    engine->time += 0.016f;
    glClearColor(0.03f, 0.035f, 0.045f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glUseProgram(engine->shaderProgram);

    float camDist = 3.2f;
    float camX = sinf(engine->camYaw) * cosf(engine->camPitch) * camDist;
    float camY = sinf(engine->camPitch) * camDist;
    float camZ = cosf(engine->camYaw) * cosf(engine->camPitch) * camDist;

    Mat4 proj = Mat4::perspective(45.0f * (M_PI / 180.0f), (float)engine->width / (float)engine->height, 0.1f, 100.0f);
    Mat4 view = Mat4::lookAt(camX, camY, camZ, 0.0f, 0.0f, 0.0f);
    Mat4 model = Mat4::rotateY(engine->time * 0.4f);

    glUniformMatrix4fv(glGetUniformLocation(engine->shaderProgram, "projection"), 1, GL_FALSE, proj.m);
    glUniformMatrix4fv(glGetUniformLocation(engine->shaderProgram, "view"), 1, GL_FALSE, view.m);
    glUniformMatrix4fv(glGetUniformLocation(engine->shaderProgram, "model"), 1, GL_FALSE, model.m);
    glUniform3f(glGetUniformLocation(engine->shaderProgram, "camPos"), camX, camY, camZ);
    glUniform1f(glGetUniformLocation(engine->shaderProgram, "time"), engine->time);

    // İki Dinamik HDR Stüdyo Işığı
    float lights[6] = {
        3.0f * cosf(engine->time), 2.5f, 3.0f * sinf(engine->time),
        -3.5f, -1.5f, 2.5f
    };
    float colors[6] = {
        28.0f, 25.0f, 22.0f, // Sıcak Ana Işık
        10.0f, 16.0f, 28.0f  // Soğuk Kenar Işığı (Rim Light)
    };
    glUniform3fv(glGetUniformLocation(engine->shaderProgram, "lightPositions"), 2, lights);
    glUniform3fv(glGetUniformLocation(engine->shaderProgram, "lightColors"), 2, colors);

    glBindVertexArray(engine->vao);
    glDrawElements(GL_TRIANGLES, engine->indexCount, GL_UNSIGNED_INT, 0);

    eglSwapBuffers(engine->display, engine->surface);
}

int32_t handleInput(android_app* app, AInputEvent* event) {
    auto* engine = (EngineState*)app->userData;
    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION) {
        int32_t action = AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK;
        float x = AMotionEvent_getX(event, 0);
        float y = AMotionEvent_getY(event, 0);
        if (action == AMOTION_EVENT_ACTION_DOWN) {
            engine->lastTouchX = x;
            engine->lastTouchY = y;
            engine->touching = true;
        } else if (action == AMOTION_EVENT_ACTION_MOVE && engine->touching) {
            engine->camYaw -= (x - engine->lastTouchX) * 0.005f;
            engine->camPitch += (y - engine->lastTouchY) * 0.005f;
            if (engine->camPitch > 1.4f) engine->camPitch = 1.4f;
            if (engine->camPitch < -1.4f) engine->camPitch = -1.4f;
            engine->lastTouchX = x;
            engine->lastTouchY = y;
        } else if (action == AMOTION_EVENT_ACTION_UP) {
            engine->touching = false;
        }
        return 1;
    }
    return 0;
}

void handleCmd(android_app* app, int32_t cmd) {
    auto* engine = (EngineState*)app->userData;
    if (cmd == APP_CMD_INIT_WINDOW && app->window != nullptr) {
        initGraphics(app, engine);
    } else if (cmd == APP_CMD_TERM_WINDOW) {
        if (engine->display != EGL_NO_DISPLAY) {
            eglMakeCurrent(engine->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (engine->context != EGL_NO_CONTEXT) eglDestroyContext(engine->display, engine->context);
            if (engine->surface != EGL_NO_SURFACE) eglDestroySurface(engine->display, engine->surface);
            eglTerminate(engine->display);
        }
        engine->display = EGL_NO_DISPLAY;
    }
}

void android_main(android_app* state) {
    EngineState engine{};
    state->userData = &engine;
    state->onAppCmd = handleCmd;
    state->onInputEvent = handleInput;

    while (true) {
        int events;
        android_poll_source* source;
        while (ALooper_pollOnce(0, nullptr, &events, (void**)&source) >= 0) {
            if (source != nullptr) source->process(state, source);
            if (state->destroyRequested != 0) return;
        }
        renderFrame(&engine);
    }
}
