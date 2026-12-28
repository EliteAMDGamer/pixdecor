#pragma once

#include <wayfire/opengl.hpp>
#include <wayfire/scene-render.hpp>
#include <wayfire/view-transform.hpp>
#include <wayfire/geometry.hpp>
#include <wayfire/option-wrapper.hpp>
#include <wayfire/toplevel-view.hpp>
#include <algorithm>
#include <cmath>
#include <string>

#include "deco-subsurface.hpp"

namespace wf
{
namespace pixdecor
{
inline const std::string corners_transformer_name = "pixdecor-app-corners";

inline wf::option_wrapper_t<int> app_corner_radius{"pixdecor/app_corner_radius"};
inline wf::option_wrapper_t<bool> round_top{"pixdecor/round_top"};
inline wf::option_wrapper_t<int> corners_border_size{"pixdecor/border_size"};
inline wf::option_wrapper_t<int> corners_shadow_radius{"pixdecor/shadow_radius"};
inline wf::option_wrapper_t<wf::color_t> corners_fg_color{"pixdecor/fg_color"};
inline wf::option_wrapper_t<wf::color_t> corners_bg_color{"pixdecor/bg_color"};
inline wf::option_wrapper_t<wf::color_t> corners_shadow_color{"pixdecor/shadow_color"};
inline wf::option_wrapper_t<wf::color_t> corners_inactive_shadow_color{"pixdecor/inactive_shadow_color"};

inline const char *corners_vertex_source =
    R"(
#version 100
attribute highp vec2 position;
attribute highp vec2 uvPosition;
varying highp vec2 uvpos;
uniform mat4 MVP;

void main()
{
    gl_Position = MVP * vec4(position.xy, 0.0, 1.0);
    uvpos = uvPosition;
}
)";

/* uvpos.y == 1 at the top of the box.
 * rect      : app content rect (box inset by decoration margins), device px.
 * radius_*  : corner radius per half, device px.
 * fill_*    : premultiplied colour painted into the cut pixels of that half.
 * *_shadow  : if > 0.5, that half's cut pixels are painted with the shadow
 *             falloff instead of fill (used only for decorated, borderless
 *             windows whose decoration shadow has a gap there). */
inline const char *corners_frag_source =
    R"(
#version 100
@builtin_ext@

varying highp vec2 uvpos;
@builtin@

precision highp float;

uniform highp vec2 box_size;
uniform highp vec4 rect;
uniform highp float radius_b;
uniform highp float radius_t;
uniform highp vec4 fill_top;
uniform highp vec4 fill_bottom;
uniform highp vec4 shadow_col;
uniform highp float shadow_r;
uniform highp float top_shadow;
uniform highp float bottom_shadow;

void main()
{
    vec4 color = get_pixel(uvpos);
    vec2 p = vec2(uvpos.x * box_size.x, (1.0 - uvpos.y) * box_size.y);
    vec2 q = p - rect.xy;

    if (q.x < 0.0 || q.y < 0.0 || q.x > rect.z || q.y > rect.w)
    {
        gl_FragColor = color;
        return;
    }

    vec2 half_size = 0.5 * rect.zw;
    vec2 c = q - half_size;
    bool top = c.y < 0.0;
    float r = top ? radius_t : radius_b;
    vec2 d = abs(c) - (half_size - vec2(r));
    float dist = length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
    float aa = 1.0 - smoothstep(-0.5, 0.5, dist);

    vec4 over = top ? fill_top : fill_bottom;
    float sflag = top ? top_shadow : bottom_shadow;
    if (sflag > 0.5)
    {
        float f = exp(-pow(max(dist, 0.0) / max(shadow_r, 1.0), 2.0));
        over = shadow_col * f;
    }

    gl_FragColor = color * aa + over * (1.0 - aa);
}
)";

class rounded_corners_t : public wf::scene::view_2d_transformer_t
{
    OpenGL::program_t *program;
    wayfire_view view;

  public:
    rounded_corners_t(wayfire_view view, OpenGL::program_t *program) :
        wf::scene::view_2d_transformer_t(view), program(program), view(view)
    {}

    class render_instance_t :
        public wf::scene::transformer_render_instance_t<wf::scene::transformer_base_node_t>
    {
        rounded_corners_t *self;
        OpenGL::program_t *program;

      public:
        render_instance_t(rounded_corners_t *self, wf::scene::damage_callback push_damage,
            wf::output_t *shown_on) :
            wf::scene::transformer_render_instance_t<wf::scene::transformer_base_node_t>(self,
                push_damage, shown_on),
            self(self), program(self->program)
        {}

        void render(const wf::scene::render_instruction_t& data) override
        {
            auto box = data.target.aligned_geometry_from_geometry_box(
                self->get_children_bounding_box());

            const float scale = data.target.scale;
            const float x = box.x, y = box.y, w = box.width, h = box.height;

            float ml = 0.0f, mt = 0.0f, mr = 0.0f, mb = 0.0f;
            bool has_deco = false;
            bool has_titlebar = false;
            if (auto toplevel = wf::toplevel_cast(self->view))
            {
                const auto& m = toplevel->toplevel()->current().margins;
                ml = m.left;
                mt = m.top;
                mr = m.right;
                mb = m.bottom;

                if (auto deco = toplevel->toplevel()->get_data<simple_decorator_t>())
                {
                    has_deco = true;
                    has_titlebar = deco->get_titlebar_height() > 0;
                } else
                {
                    /* Undecorated (CSD): no frame, margins are 0. */
                    ml = mt = mr = mb = 0.0f;
                }
            }

            float rxL = ml;
            float ryL = mt;
            float rwL = w - ml - mr;
            float rhL = h - mt - mb;
            if ((rwL <= 1.0f) || (rhL <= 1.0f))
            {
                rxL = 0.0f;
                ryL = 0.0f;
                rwL = w;
                rhL = h;
            }

            const float rx = rxL * scale;
            const float ry = ryL * scale;
            const float rw = rwL * scale;
            const float rh = rhL * scale;

            const float max_r = 0.5f * std::min(rw, rh);
            const float r_b = std::clamp(float((int)app_corner_radius) * scale, 0.0f, max_r);
            const float r_t = bool(round_top) ? r_b : 0.0f;

            auto tl = wf::toplevel_cast(self->view);
            const bool active = tl && tl->activated;
            const wf::color_t decor = active ?
                (wf::color_t)corners_fg_color : (wf::color_t)corners_bg_color;
            const wf::color_t shc = active ?
                (wf::color_t)corners_shadow_color : (wf::color_t)corners_inactive_shadow_color;

            const glm::vec4 decor_pm(decor.r * decor.a, decor.g * decor.a,
                decor.b * decor.a, decor.a);
            const glm::vec4 shc_pm(shc.r * shc.a, shc.g * shc.a, shc.b * shc.a, shc.a);

            const bool border = (int)corners_border_size > 0;

            glm::vec4 fill_top(0.0f);
            glm::vec4 fill_bottom(0.0f);
            float top_shadow = 0.0f;
            float bottom_shadow = 0.0f;

            if (!has_deco)
            {
                /* CSD / GTK4: there is no decoration and no decoration shadow,
                 * so the cut must be a plain transparent cut on all four sides.
                 * Painting anything here produces the corner triangles. */
            } else if (border)
            {
                fill_top = decor_pm;
                fill_bottom = decor_pm;
            } else
            {
                fill_bottom = glm::vec4(0.0f);
                bottom_shadow = 1.0f;
                if (has_titlebar)
                {
                    fill_top = decor_pm;
                } else
                {
                    fill_top = glm::vec4(0.0f);
                    top_shadow = 1.0f;
                }
            }

            if (!bool(round_top))
            {
                fill_top = glm::vec4(0.0f);
                top_shadow = 0.0f;
            }

            float vert[] =
            {
                x, y, x + w, y, x + w, y + h,
                x, y, x + w, y + h, x, y + h,
            };
            float uv[] =
            {
                0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f,
                0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f,
            };

            data.pass->custom_gles_subpass(data.target, [&]
            {
                auto tex = wf::gles_texture_t{this->get_texture(scale)};
                wf::gles::bind_render_buffer(data.target);
                wf::gles::for_each_scissor_rect(data.target, data.damage, [&]
                {
                    program->use(tex.type);
                    program->set_active_texture(tex);
                    program->attrib_pointer("position", 2, 0, vert);
                    program->attrib_pointer("uvPosition", 2, 0, uv);
                    program->uniformMatrix4f("MVP",
                        wf::gles::render_target_aligned_orthographic_projection(data.target));
                    program->uniform2f("box_size", w * scale, h * scale);
                    program->uniform4f("rect", glm::vec4(rx, ry, rw, rh));
                    program->uniform1f("radius_b", r_b);
                    program->uniform1f("radius_t", r_t);
                    program->uniform4f("fill_top", fill_top);
                    program->uniform4f("fill_bottom", fill_bottom);
                    program->uniform4f("shadow_col", shc_pm);
                    program->uniform1f("shadow_r", float((int)corners_shadow_radius) * scale);
                    program->uniform1f("top_shadow", top_shadow);
                    program->uniform1f("bottom_shadow", bottom_shadow);
                    GL_CALL(glEnable(GL_BLEND));
                    GL_CALL(glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA));
                    GL_CALL(glDrawArrays(GL_TRIANGLES, 0, 6));
                    GL_CALL(glDisable(GL_BLEND));
                    program->deactivate();
                });
            });
        }
    };

    void gen_render_instances(std::vector<wf::scene::render_instance_uptr>& instances,
        wf::scene::damage_callback push_damage, wf::output_t *shown_on) override
    {
        instances.push_back(std::make_unique<render_instance_t>(this, push_damage, shown_on));
    }
};
}
}
