#include "GlProgram.h"

#include <string>

using namespace juce::gl;

namespace luminous::render {
namespace {

/// 编译一个 shader；失败时把 info log 写进 error。
GLuint compile(GLenum type, const char* source, std::string& error) {
    const GLuint shader = glCreateShader(type);
    if (shader == 0) {
        error = "glCreateShader failed";
        return 0;
    }

    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint length = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(length > 1 ? length : 1), '\0');
        glGetShaderInfoLog(shader, length, nullptr, log.data());
        error = (type == GL_VERTEX_SHADER ? "vertex: " : "fragment: ") + log;
        glDeleteShader(shader);
        return 0;
    }

    return shader;
}

}  // namespace

bool GlProgram::build(const char* vertexSource, const char* fragmentSource,
                      std::string& error) {
    const GLuint vertex = compile(GL_VERTEX_SHADER, vertexSource, error);
    if (vertex == 0) return false;

    const GLuint fragment = compile(GL_FRAGMENT_SHADER, fragmentSource, error);
    if (fragment == 0) {
        glDeleteShader(vertex);
        return false;
    }

    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);

    // 链接后即可删除 shader 对象，程序会持有引用。
    glDeleteShader(vertex);
    glDeleteShader(fragment);

    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint length = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(length > 1 ? length : 1), '\0');
        glGetProgramInfoLog(program, length, nullptr, log.data());
        error = "link: " + log;
        glDeleteProgram(program);
        return false;
    }

    release();
    program_ = program;
    uniforms_.clear();
    return true;
}

void GlProgram::release() {
    if (program_ != 0) {
        glDeleteProgram(program_);
        program_ = 0;
    }
    uniforms_.clear();
}

void GlProgram::use() const {
    if (program_ != 0) glUseProgram(program_);
}

GLint GlProgram::uniform(const char* name) const {
    if (program_ == 0 || name == nullptr) return -1;

    for (const auto& entry : uniforms_) {
        if (entry.first == name) return entry.second;
    }

    const GLint location = glGetUniformLocation(program_, name);
    uniforms_.emplace_back(std::string(name), location);
    return location;
}

void GlProgram::set1f(const char* name, float value) const {
    glUniform1f(uniform(name), value);
}

void GlProgram::set1i(const char* name, int value) const {
    glUniform1i(uniform(name), value);
}

void GlProgram::set2f(const char* name, float x, float y) const {
    glUniform2f(uniform(name), x, y);
}

void GlProgram::set3f(const char* name, float x, float y, float z) const {
    glUniform3f(uniform(name), x, y, z);
}

void GlProgram::set3fv(const char* name, int count, const float* values) const {
    glUniform3fv(uniform(name), count, values);
}

void GlProgram::set4fv(const char* name, int count, const float* values) const {
    glUniform4fv(uniform(name), count, values);
}

void GlProgram::set1fv(const char* name, int count, const float* values) const {
    glUniform1fv(uniform(name), count, values);
}

}  // namespace luminous::render
