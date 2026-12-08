#include "render/gl_util.h"

#include <stdexcept>

namespace wx {

namespace {
GLuint compile(const std::string& name, GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        throw std::runtime_error("shader '" + name + "' (" + (type == GL_VERTEX_SHADER ? "vertex" : "fragment") +
                                 ") failed to compile:\n" + log);
    }
    return s;
}
}  // namespace

GLuint makeProgram(const std::string& name, const char* vertexSrc, const char* fragmentSrc) {
    GLuint vs = compile(name, GL_VERTEX_SHADER, vertexSrc);
    GLuint fs = compile(name, GL_FRAGMENT_SHADER, fragmentSrc);
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        throw std::runtime_error("program '" + name + "' failed to link:\n" + log);
    }
    return p;
}

}  // namespace wx
