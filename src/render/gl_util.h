// OpenGL helpers: shader programs and uniform setters.
#pragma once
#include <epoxy/gl.h>
#include <string>

#include "core/math.h"

namespace wx {

// Compiles and links a program. Throws std::runtime_error with the driver log on failure.
GLuint makeProgram(const std::string& name, const char* vertexSrc, const char* fragmentSrc);

// A 64^3 single-channel texture of smooth noise that tiles in every direction, with mipmaps.
// Values average 0.5.
GLuint makeNoiseTexture3D();

inline void setVec3(GLuint prog, const char* name, const dvec3& v) {
    glUniform3f(glGetUniformLocation(prog, name), float(v.x), float(v.y), float(v.z));
}
inline void setFloat(GLuint prog, const char* name, double v) { glUniform1f(glGetUniformLocation(prog, name), float(v)); }
inline void setInt(GLuint prog, const char* name, int v) { glUniform1i(glGetUniformLocation(prog, name), v); }
inline void setMat4(GLuint prog, const char* name, const Mat4& m) {
    glUniformMatrix4fv(glGetUniformLocation(prog, name), 1, GL_FALSE, m.m);
}

}  // namespace wx
