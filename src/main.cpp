#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#include "engine/common/average_timer.hpp"
#include "engine/common/color_utils.hpp"
#include "engine/common/number_generator.hpp"
#include "engine/window_context_handler.hpp"
#include "physics/physics.hpp"
#include "renderer/renderer.hpp"
#include "thread_pool/thread_pool.hpp"


struct TargetPoint
{
    Vec2f        position;
    ParticleRole role      = ParticleRole::TopText;
    bool         is_border = false;
};


struct FireworkShell
{
    Vec2f                 position;
    Vec2f                 velocity;
    sf::Color             color;
    float                 fuse_timer = 0.46f;
    bool                  exploded   = false;
    std::vector<uint32_t> spark_indices;
};


struct EndScreenDirector
{
    PhysicSolver&              solver;
    tp::ThreadPool&            thread_pool;
    std::vector<TargetPoint>   targets;
    std::vector<FireworkShell> fireworks;

    float       stage_time        = 0.0f;
    uint32_t    cycle_count       = 0;
    bool        paused            = false;
    bool        lock_finale       = false;
    bool        show_hud          = true;
    bool        supernova_fired   = false;
    bool        targets_assigned  = false;
    float       firework_cooldown = 0.35f;
    float       beat_cooldown     = 0.0f;
    std::string current_act_name  = "ACT I: SUPERNOVA CANNONS & VORTEX CLASH";

    EndScreenDirector(PhysicSolver& solver_, tp::ThreadPool& tp, sf::Font const& font)
        : solver{solver_}
        , thread_pool{tp}
    {
        buildTargets(font);
        seedInitialGalaxy();
    }

    void buildTargets(sf::Font const& font)
    {
        targets.clear();

        // 4x supersampled offscreen render texture (1600x900 for 400x225 world)
        uint32_t const    tex_w = static_cast<uint32_t>(solver.world_size.x * 4.0f);
        uint32_t const    tex_h = static_cast<uint32_t>(solver.world_size.y * 4.0f);
        sf::RenderTexture render_tex{{tex_w, tex_h}};
        render_tex.clear(sf::Color::Black);

        // 1. Top line: "THANKS FOR"
        sf::Text top_text{font, "THANKS FOR", 148};
        top_text.setStyle(sf::Text::Bold);
        top_text.setLetterSpacing(1.15f);
        top_text.setFillColor(sf::Color::White);
        top_text.setOutlineColor(sf::Color::White);
        top_text.setOutlineThickness(3.0f);
        {
            sf::FloatRect const b = top_text.getLocalBounds();
            float const max_w     = static_cast<float>(tex_w) * 0.84f;
            if (b.size.x > max_w) {
                float const s = max_w / b.size.x;
                top_text.setScale({s, s});
            }
            top_text.setOrigin({b.position.x + b.size.x * 0.5f, b.position.y + b.size.y * 0.5f});
            top_text.setPosition({static_cast<float>(tex_w) * 0.5f, 192.0f});
        }
        render_tex.draw(top_text);

        // 2. Main line: "WATCHING!"
        sf::Text bot_text{font, "WATCHING!", 192};
        bot_text.setStyle(sf::Text::Bold);
        bot_text.setLetterSpacing(1.10f);
        bot_text.setFillColor(sf::Color::White);
        bot_text.setOutlineColor(sf::Color::White);
        bot_text.setOutlineThickness(3.8f);
        {
            sf::FloatRect const b = bot_text.getLocalBounds();
            float const max_w     = static_cast<float>(tex_w) * 0.90f;
            if (b.size.x > max_w) {
                float const s = max_w / b.size.x;
                bot_text.setScale({s, s});
            }
            bot_text.setOrigin({b.position.x + b.size.x * 0.5f, b.position.y + b.size.y * 0.5f});
            bot_text.setPosition({static_cast<float>(tex_w) * 0.5f, 412.0f});
        }
        render_tex.draw(bot_text);
        render_tex.display();

        sf::Image const img = render_tex.getTexture().copyToImage();

        auto isTextPixel = [&](float const wx, float const wy) -> bool {
            int const px = std::clamp(static_cast<int>(wx * 4.0f), 0, static_cast<int>(tex_w) - 1);
            int const py = std::clamp(static_cast<int>(wy * 4.0f), 0, static_cast<int>(tex_h) - 1);
            return img.getPixel({static_cast<uint32_t>(px), static_cast<uint32_t>(py)}).r > 128;
        };

        // Hexagonal lattice with neighbor distance >= 1.06 (> 1.0 collision diameter) for zero jitter!
        float constexpr dy = 0.92f;
        float constexpr dx = 1.06f;
        uint32_t row       = 0;

        for (float wy = 10.0f; wy < solver.world_size.y - 12.0f; wy += dy, ++row) {
            float const x_offset = (row % 2 == 1) ? (dx * 0.5f) : 0.0f;
            for (float wx = 10.0f + x_offset; wx < solver.world_size.x - 10.0f; wx += dx) {
                // Check text rows first
                if (wy < 136.0f && isTextPixel(wx, wy)) {
                    bool border = false;
                    constexpr float r_check = 1.10f;
                    Vec2f const offsets[8] = {
                        {r_check, 0.0f}, {-r_check, 0.0f}, {0.0f, r_check}, {0.0f, -r_check},
                        {0.80f, 0.80f}, {-0.80f, 0.80f}, {0.80f, -0.80f}, {-0.80f, -0.80f}
                    };
                    for (Vec2f const& off : offsets) {
                        if (!isTextPixel(wx + off.x, wy + off.y)) {
                            border = true;
                            break;
                        }
                    }
                    ParticleRole const role = (wy < 74.0f) ? ParticleRole::TopText : ParticleRole::BottomText;
                    targets.push_back(TargetPoint{{wx, wy}, role, border});
                    continue;
                }

                // Bottom YouTube End-Screen Badges (centered around y = 165.0)
                if (wy >= 140.0f && wy <= 190.0f) {
                    // A. Center YouTube Play Button Badge (x = 200, y = 165.0)
                    {
                        Vec2f const p{wx - solver.world_size.x * 0.5f, wy - 165.0f};
                        Vec2f const b{26.0f, 16.5f};
                        float constexpr corner_r = 6.2f;
                        Vec2f const q{std::abs(p.x) - (b.x - corner_r), std::abs(p.y) - (b.y - corner_r)};
                        float const sd_box = std::sqrt(std::max(q.x, 0.0f) * std::max(q.x, 0.0f) + std::max(q.y, 0.0f) * std::max(q.y, 0.0f))
                                           + std::min(std::max(q.x, q.y), 0.0f) - corner_r;
                        if (sd_box <= 0.0f) {
                            float const tri_half_h = 8.6f * (9.6f - p.x) / 16.0f;
                            bool const  in_tri     = (p.x >= -6.4f && p.x <= 9.6f && std::abs(p.y) <= tri_half_h);
                            if (in_tri) {
                                float const d_left = p.x - (-6.4f);
                                float const d_diag = tri_half_h - std::abs(p.y);
                                bool const  border = (std::min(d_left, d_diag) < 1.0f);
                                targets.push_back(TargetPoint{{wx, wy}, ParticleRole::PlayTriangle, border});
                            } else if (sd_box < -0.05f) {
                                bool const border = (sd_box > -1.1f);
                                targets.push_back(TargetPoint{{wx, wy}, ParticleRole::PlayButton, border});
                            }
                            continue;
                        }
                    }

                    // B. Left 5-Pointed Golden Star Badge (x = 90.0, y = 165.0)
                    {
                        Vec2f const p{wx - 90.0f, wy - 165.0f};
                        float const d = MathVec2::length(p);
                        if (d <= 18.5f) {
                            float const ang        = std::atan2(p.y, p.x) + Math::PI * 0.5f;
                            float constexpr sector = Math::TwoPI / 5.0f;
                            float constexpr half_s = sector * 0.5f;
                            float const mod_ang    = std::fmod(std::fmod(ang, sector) + sector, sector);
                            float const theta      = std::abs(mod_ang - half_s);
                            Vec2f const p0{17.8f, 0.0f};
                            Vec2f const p1{7.6f * std::cos(half_s), 7.6f * std::sin(half_s)};
                            Vec2f const edge = p1 - p0;
                            Vec2f const n    = Vec2f{edge.y, -edge.x} / MathVec2::length(edge);
                            Vec2f const pt{d * std::cos(theta), d * std::sin(theta)};
                            float const sd_star = MathVec2::dot(pt - p0, n);
                            if (sd_star <= 0.0f) {
                                bool const border = (sd_star > -1.1f);
                                targets.push_back(TargetPoint{{wx, wy}, ParticleRole::StarIcon, border});
                                continue;
                            }
                        }
                    }

                    // C. Right Ruby Heart Badge (x = 310.0, y = 165.0)
                    {
                        float const u = (wx - 310.0f) / 14.5f;
                        float const v = -(wy - 166.5f) / 14.5f;
                        if (std::abs(u) < 1.35f && std::abs(v) < 1.35f) {
                            float const dv = 1.22f * v - std::sqrt(std::abs(u) + 0.001f);
                            float const h  = u * u + dv * dv;
                            if (h <= 1.06f) {
                                bool const border = (h >= 0.82f);
                                targets.push_back(TargetPoint{{wx, wy}, ParticleRole::HeartIcon, border});
                                continue;
                            }
                        }
                    }
                }
            }
        }
    }

    void resetShow()
    {
        solver.objects.clear();
        solver.grid.clear();
        solver.shockwaves.clear();
        fireworks.clear();

        stage_time               = 0.0f;
        solver.sim_time          = 0.0f;
        solver.assembly_progress = 0.0f;
        solver.crumble_active    = false;
        solver.crumble_progress  = 0.0f;
        solver.vortex_active     = true;
        solver.twin_vortex       = true;
        solver.vortex_strength   = 1.0f;
        solver.fountains_active  = false;
        solver.halo_swirl_active = false;
        solver.wave_dance_active = false;
        supernova_fired          = false;
        targets_assigned         = false;
        firework_cooldown        = 0.35f;
        beat_cooldown            = 0.0f;
        seedInitialGalaxy();
    }

    void seedInitialGalaxy()
    {
        // Seed two counter-rotating spiral galaxies at t=0 so the screen is immediately spectacular
        Vec2f const centers[2] = {
            {solver.world_size.x * 0.30f, solver.world_size.y * 0.50f},
            {solver.world_size.x * 0.70f, solver.world_size.y * 0.50f}
        };
        for (int g = 0; g < 2; ++g) {
            float const spin = (g == 0) ? 1.0f : -1.0f;
            for (uint32_t i = 0; i < 5500; ++i) {
                float const r     = 1.25f * std::sqrt(static_cast<float>(i) * 0.45f);
                float const theta = static_cast<float>(i) * 2.3999632f;
                Vec2f const offset{r * std::cos(theta), r * std::sin(theta)};
                Vec2f const pos = centers[g] + offset;
                if (pos.x < 4.0f || pos.x > solver.world_size.x - 4.0f || pos.y < 4.0f || pos.y > solver.world_size.y - 4.0f) {
                    continue;
                }
                auto const    id   = solver.createObject(pos);
                PhysicObject& obj  = solver.objects[id];
                Vec2f const   tang = MathVec2::normal(offset / (r + 0.01f)) * spin;
                obj.last_position  = obj.position - tang * 0.48f;
                obj.role           = ParticleRole::FreeFluid;
                obj.has_home       = false;
                obj.glow           = 0.45f;
                obj.phase_offset   = static_cast<float>(id) * 0.00025f;
                obj.color          = ColorUtils::getRainbow(obj.phase_offset);
            }
        }
    }

    void spawnCannonStreams()
    {
        uint32_t constexpr max_objects = 28000;
        if (solver.objects.size() >= max_objects || stage_time > 2.8f) {
            return;
        }

        // 8 high-pressure multi-angle particle cannons around the arena
        struct Cannon
        {
            Vec2f pos;
            Vec2f dir;
        };
        Cannon const cannons[8] = {
            {{5.0f, 24.0f}, {0.62f, 0.20f}},
            {{5.0f, 112.0f}, {0.66f, 0.0f}},
            {{5.0f, 195.0f}, {0.62f, -0.24f}},
            {{solver.world_size.x - 5.0f, 24.0f}, {-0.62f, 0.20f}},
            {{solver.world_size.x - 5.0f, 112.0f}, {-0.66f, 0.0f}},
            {{solver.world_size.x - 5.0f, 195.0f}, {-0.62f, -0.24f}},
            {{solver.world_size.x * 0.26f, solver.world_size.y - 5.0f}, {0.22f, -0.62f}},
            {{solver.world_size.x * 0.74f, solver.world_size.y - 5.0f}, {-0.22f, -0.62f}}
        };

        for (uint32_t c{0}; c < 8; ++c) {
            Vec2f const dir_n = MathVec2::normalize(cannons[c].dir);
            Vec2f const perp  = MathVec2::normal(dir_n);
            for (int32_t row = 0; row < 2; ++row) {
                for (int32_t k = -4; k <= 4; ++k) {
                    if (solver.objects.size() >= max_objects) {
                        break;
                    }
                    Vec2f const spawn_pos = cannons[c].pos + perp * (static_cast<float>(k) * 1.12f) + dir_n * (static_cast<float>(row) * 1.12f);
                    auto const  id        = solver.createObject(spawn_pos);
                    PhysicObject& obj     = solver.objects[id];
                    obj.last_position     = obj.position - cannons[c].dir;
                    obj.role              = ParticleRole::FreeFluid;
                    obj.has_home          = false;
                    obj.glow              = 0.40f;
                    obj.phase_offset      = static_cast<float>(id) * 0.00025f;
                    obj.color             = ColorUtils::getRainbow(obj.phase_offset + solver.sim_time * 1.5f);
                }
            }
        }
    }

    // Assign each TargetPoint to its closest unassigned particle in 2D space so ZERO free particles get trapped inside letters!
    void assignTargetsToParticles()
    {
        if (solver.objects.size() < targets.size()) {
            return;
        }

        uint32_t const total_objs = static_cast<uint32_t>(solver.objects.size());
        for (PhysicObject& obj : solver.objects.data) {
            obj.has_home  = false;
            obj.role      = ParticleRole::FreeFluid;
            obj.is_border = false;
        }

        // Bucket particles into 40 X-strips for fast 2D nearest-neighbor claiming
        constexpr int num_strips = 40;
        float const   strip_w    = solver.world_size.x / static_cast<float>(num_strips);
        std::vector<uint32_t> strips[num_strips];
        for (uint32_t i{0}; i < total_objs; ++i) {
            int const s = std::clamp(static_cast<int>(solver.objects.data[i].position.x / strip_w), 0, num_strips - 1);
            strips[s].push_back(i);
        }

        std::vector<uint8_t> claimed(total_objs, 0);

        for (TargetPoint const& tp : targets) {
            int const center_s = std::clamp(static_cast<int>(tp.position.x / strip_w), 0, num_strips - 1);
            uint32_t  best_idx = UINT32_MAX;
            float     best_d2  = std::numeric_limits<float>::max();

            // Expand strip search radius until we find the closest unclaimed particle
            for (int radius = 0; radius < num_strips; ++radius) {
                int const s_min = std::max(0, center_s - radius);
                int const s_max = std::min(num_strips - 1, center_s + radius);
                for (int s = s_min; s <= s_max; ++s) {
                    if (radius > 1 && s != s_min && s != s_max) {
                        continue;
                    }
                    for (uint32_t const idx : strips[s]) {
                        if (claimed[idx]) {
                            continue;
                        }
                        float const d2 = MathVec2::length2(solver.objects.data[idx].position - tp.position);
                        if (d2 < best_d2) {
                            best_d2  = d2;
                            best_idx = idx;
                        }
                    }
                }
                if (best_idx != UINT32_MAX && radius >= 1) {
                    break;
                }
            }

            if (best_idx != UINT32_MAX) {
                claimed[best_idx]   = 1;
                PhysicObject& obj   = solver.objects.data[best_idx];
                obj.has_home        = true;
                obj.home_position   = tp.position;
                obj.role            = tp.role;
                obj.is_border       = tp.is_border;
            }
        }

        targets_assigned = true;
    }

    void launchFirework(Vec2f const target_burst_pos = {-1.0f, -1.0f})
    {
        float const launch_x = (target_burst_pos.x > 0.0f)
            ? std::clamp(target_burst_pos.x, 45.0f, solver.world_size.x - 45.0f)
            : RNGf::getRange(45.0f, solver.world_size.x - 45.0f);
        float const launch_y = solver.world_size.y - 12.0f;

        FireworkShell shell;
        shell.position   = {launch_x, launch_y};
        shell.velocity   = {RNGf::getRange(-0.08f, 0.08f), -0.74f};
        shell.fuse_timer = RNGf::getRange(0.35f, 0.50f);
        shell.color      = ColorUtils::getRainbow(RNGf::getUnder(Math::TwoPI));

        // Gather up to 140 free fluid particles near the bottom to form the firework shell
        for (uint32_t i{0}; i < solver.objects.size() && shell.spark_indices.size() < 140; ++i) {
            PhysicObject& obj = solver.objects.data[i];
            if (!obj.has_home && obj.role == ParticleRole::FreeFluid && obj.position.y > solver.world_size.y - 36.0f) {
                if (std::abs(obj.position.x - launch_x) < 40.0f) {
                    obj.role  = ParticleRole::Firework;
                    obj.timer = 1.5f;
                    obj.glow  = 0.95f;
                    shell.spark_indices.push_back(i);
                }
            }
        }

        if (!shell.spark_indices.empty()) {
            fireworks.push_back(std::move(shell));
        }
    }

    void updateFireworks(float const dt)
    {
        for (FireworkShell& shell : fireworks) {
            if (!shell.exploded) {
                shell.fuse_timer -= dt;
                shell.position += shell.velocity * (dt * 60.0f * static_cast<float>(solver.sub_steps) * 0.45f);

                // Pull rising comet particles together
                for (uint32_t const idx : shell.spark_indices) {
                    if (idx >= solver.objects.size()) {
                        continue;
                    }
                    PhysicObject& obj = solver.objects.data[idx];
                    obj.last_position = obj.position - shell.velocity;
                    obj.color         = sf::Color{255, 250, 210};
                    obj.glow          = 1.0f;
                }

                if (shell.fuse_timer <= 0.0f) {
                    shell.exploded    = true;
                    Vec2f burst_point = shell.position;
                    if (!shell.spark_indices.empty() && shell.spark_indices[0] < solver.objects.size()) {
                        burst_point = solver.objects.data[shell.spark_indices[0]].position;
                    }
                    // Explode sparks radially in double-ring / star burst!
                    uint32_t const n = static_cast<uint32_t>(shell.spark_indices.size());
                    for (uint32_t k{0}; k < n; ++k) {
                        uint32_t const idx = shell.spark_indices[k];
                        if (idx >= solver.objects.size()) {
                            continue;
                        }
                        PhysicObject& obj     = solver.objects.data[idx];
                        float const   angle   = (static_cast<float>(k) / static_cast<float>(n)) * Math::TwoPI;
                        float const   ring    = (k % 2 == 0) ? 0.72f : 0.44f;
                        float const   star_m  = 1.0f + 0.22f * std::cos(angle * 5.0f);
                        Vec2f const burst_vel = Vec2f{std::cos(angle), std::sin(angle)} * (ring * star_m);
                        obj.last_position     = obj.position - burst_vel;
                        obj.color             = (k % 3 == 0) ? sf::Color{255, 255, 235} : shell.color;
                        obj.glow              = 1.0f;
                        obj.timer             = 1.10f;
                    }
                    solver.addShockwave(burst_point, 80.0f, 240.0f, 0.52f, shell.color);
                }
            }
        }

        // Decay firework spark timers and return them to free fluid pool
        for (PhysicObject& obj : solver.objects.data) {
            if (obj.role == ParticleRole::Firework) {
                obj.timer -= dt;
                if (obj.timer <= 0.0f) {
                    obj.role = ParticleRole::FreeFluid;
                    obj.glow = 0.25f;
                }
            }
        }

        fireworks.erase(
            std::remove_if(fireworks.begin(), fireworks.end(), [](FireworkShell const& s) {
                return s.exploded;
            }),
            fireworks.end()
        );
    }

    void triggerSupernovaBlast()
    {
        Vec2f const center{solver.world_size.x * 0.5f, solver.world_size.y * 0.5f};
        solver.addShockwave(center, 250.0f, 320.0f, 0.75f, sf::Color{255, 220, 120});
        solver.addShockwave(center, 210.0f, 240.0f, 0.55f, sf::Color{80, 220, 255});

        thread_pool.dispatch(static_cast<uint32_t>(solver.objects.size()), [&](uint32_t const start, uint32_t const end) {
            for (uint32_t i{start}; i < end; ++i) {
                PhysicObject& obj = solver.objects.data[i];
                Vec2f const d     = obj.position - center;
                float const len   = std::sqrt(MathVec2::length2(d) + 0.5f);
                Vec2f const dir   = d / len;
                float const speed = 0.14f + 0.34f * std::fmod(static_cast<float>(i) * 0.6180339f, 1.0f);
                obj.last_position = obj.position - dir * speed;
                obj.glow          = 0.90f;
            }
        });
    }

    void updateColors()
    {
        float const    t  = solver.sim_time;
        uint32_t const th = solver.color_theme % 4;

        thread_pool.dispatch(static_cast<uint32_t>(solver.objects.size()), [&](uint32_t const start, uint32_t const end) {
            for (uint32_t i{start}; i < end; ++i) {
                PhysicObject& obj = solver.objects.data[i];
                Vec2f const   vel = obj.position - obj.last_position;
                float const   spd = MathVec2::length(vel);

                obj.glow = std::max(0.20f, obj.glow * 0.95f);

                if (obj.role == ParticleRole::Firework) {
                    continue;
                }

                float local_assemble = 0.0f;
                if (obj.has_home && solver.assembly_progress > 0.0f) {
                    float const norm_x = obj.home_position.x / solver.world_size.x;
                    local_assemble     = std::clamp((solver.assembly_progress - norm_x * 0.45f) / 0.45f, 0.0f, 1.0f);
                    if (solver.crumble_active) {
                        float const norm_y       = obj.home_position.y / solver.world_size.y;
                        float const crumble_wave = std::clamp((solver.crumble_progress - (1.0f - norm_y) * 0.35f - norm_x * 0.25f) / 0.35f, 0.0f, 1.0f);
                        local_assemble *= (1.0f - crumble_wave);
                    }
                }

                if (!obj.has_home || local_assemble < 0.05f) {
                    float const hue_phase = obj.phase_offset + t * 0.55f + obj.position.x * 0.004f + static_cast<float>(th) * 1.2f;
                    sf::Color   fluid_col = ColorUtils::getRainbow(hue_phase);
                    float const boost     = std::clamp(spd * 0.9f, 0.0f, 0.42f);
                    obj.color             = ColorUtils::interpolate(fluid_col, sf::Color::White, boost);
                    obj.glow              = std::max(obj.glow, 0.18f + boost * 0.45f);
                    continue;
                }

                sf::Color   target_col = sf::Color::White;
                float const nx         = obj.home_position.x / solver.world_size.x;
                float const shimmer    = 0.5f + 0.5f * std::sin(t * 4.5f - obj.home_position.x * 0.07f + obj.home_position.y * 0.05f);

                switch (obj.role) {
                    case ParticleRole::TopText: {
                        if (th == 0) {
                            sf::Color const c1{255, 220, 55};
                            sf::Color const c2{255, 115, 45};
                            target_col = ColorUtils::interpolate(c1, c2, 0.5f + 0.5f * std::sin(nx * 4.0f - t * 2.2f));
                            if (obj.is_border) {
                                target_col = sf::Color{255, 252, 215};
                            }
                        } else if (th == 1) {
                            target_col = ColorUtils::interpolate(sf::Color{40, 255, 220}, sf::Color{180, 255, 60}, nx);
                            if (obj.is_border) {
                                target_col = sf::Color{235, 255, 250};
                            }
                        } else if (th == 2) {
                            target_col = ColorUtils::interpolate(sf::Color{255, 245, 230}, sf::Color{255, 200, 90}, shimmer * 0.5f);
                            if (obj.is_border) {
                                target_col = sf::Color::White;
                            }
                        } else {
                            target_col = ColorUtils::getRainbow(nx * 3.0f - t * 1.8f);
                            if (obj.is_border) {
                                target_col = sf::Color::White;
                            }
                        }
                        break;
                    }
                    case ParticleRole::BottomText: {
                        if (th == 0) {
                            float const wave = 0.5f + 0.5f * std::sin(nx * 5.0f - t * 2.8f);
                            sf::Color const c_left{0, 235, 255};
                            sf::Color const c_mid{165, 80, 255};
                            sf::Color const c_right{255, 55, 180};
                            target_col = (wave < 0.5f)
                                ? ColorUtils::interpolate(c_left, c_mid, wave * 2.0f)
                                : ColorUtils::interpolate(c_mid, c_right, (wave - 0.5f) * 2.0f);
                            if (obj.is_border) {
                                target_col = sf::Color{235, 255, 255};
                            }
                        } else if (th == 1) {
                            target_col = ColorUtils::interpolate(sf::Color{255, 60, 190}, sf::Color{255, 190, 40}, nx);
                            if (obj.is_border) {
                                target_col = sf::Color{255, 245, 250};
                            }
                        } else if (th == 2) {
                            target_col = ColorUtils::interpolate(sf::Color{255, 45, 65}, sf::Color{255, 160, 50}, nx);
                            if (obj.is_border) {
                                target_col = sf::Color{255, 240, 235};
                            }
                        } else {
                            target_col = ColorUtils::getRainbow(nx * 4.5f - t * 2.6f + 1.5f);
                            if (obj.is_border) {
                                target_col = sf::Color::White;
                            }
                        }
                        break;
                    }
                    case ParticleRole::PlayButton: {
                        target_col = obj.is_border ? sf::Color{255, 130, 140} : sf::Color{240, 22, 48};
                        break;
                    }
                    case ParticleRole::PlayTriangle: {
                        target_col = sf::Color{255, 255, 255};
                        break;
                    }
                    case ParticleRole::StarIcon: {
                        target_col = obj.is_border ? sf::Color{255, 255, 220} : ColorUtils::interpolate(sf::Color{255, 205, 20}, sf::Color{255, 240, 110}, shimmer);
                        break;
                    }
                    case ParticleRole::HeartIcon: {
                        target_col = obj.is_border ? sf::Color{255, 210, 230} : ColorUtils::interpolate(sf::Color{255, 35, 115}, sf::Color{255, 95, 165}, shimmer);
                        break;
                    }
                    default:
                        break;
                }

                // Specular highlight wave + kinetic collision flash
                float const dist_home = MathVec2::length(obj.position - obj.home_position);
                float const impact    = std::clamp((dist_home - 2.0f) * 0.10f + spd * 1.3f, 0.0f, 0.65f);
                float const spec_band = Math::gaussian(std::fmod(t * 140.0f, solver.world_size.x + 140.0f) - 70.0f, 0.50f, obj.home_position.x + obj.home_position.y * 0.35f, 16.0f);
                float const highlight = std::clamp(impact + spec_band, 0.0f, 0.80f);

                sf::Color const final_target_col = ColorUtils::interpolate(target_col, sf::Color::White, highlight);
                sf::Color const fluid_col        = ColorUtils::getRainbow(obj.phase_offset + t * 0.5f);
                obj.color                        = ColorUtils::interpolate(fluid_col, final_target_col, local_assemble);
                obj.glow                         = (obj.is_border ? 0.48f : 0.30f) + highlight * 0.40f;
            }
        });
    }

    void update(float const dt)
    {
        if (paused) {
            return;
        }

        stage_time += dt;
        spawnCannonStreams();

        // Choreographed 24-second multi-act timeline
        if (stage_time < 1.9f) {
            current_act_name         = "ACT I: HIGH-PRESSURE CANNONS & TWIN GALAXY VORTEX";
            solver.vortex_active     = true;
            solver.twin_vortex       = true;
            solver.vortex_strength   = 1.0f;
            solver.fountains_active  = false;
            solver.halo_swirl_active = false;
        } else if (stage_time < 2.9f) {
            current_act_name       = "ACT I: CENTRAL SUPER-VORTEX COMPRESSION";
            solver.vortex_active   = true;
            solver.twin_vortex     = false;
            solver.vortex_strength = 1.25f;
        } else if (stage_time < 3.4f) {
            current_act_name     = "ACT I: SUPERNOVA SHOCKWAVE DETONATION!";
            solver.vortex_active = false;
            if (!supernova_fired) {
                supernova_fired = true;
                triggerSupernovaBlast();
            }
        } else if (stage_time < 5.6f) {
            current_act_name = "ACT II: MAGNETIC CRYSTAL ASSEMBLY — THANKS FOR WATCHING!";
            if (!targets_assigned) {
                assignTargetsToParticles();
            }
            solver.vortex_active     = false;
            solver.fountains_active  = false;
            solver.wave_dance_active = false;
            solver.assembly_progress = std::min(1.55f, (stage_time - 3.4f) * 0.78f);
        } else if (stage_time < 12.0f || lock_finale) {
            current_act_name         = "ACT III: BELLAGIO FOUNTAINS & FIREWORKS";
            solver.assembly_progress = 1.55f;
            solver.crumble_active    = false;
            solver.fountains_active  = true;
            solver.halo_swirl_active = false;
            solver.wave_dance_active = true;

            firework_cooldown -= dt;
            if (firework_cooldown <= 0.0f) {
                launchFirework();
                firework_cooldown = RNGf::getRange(0.55f, 0.90f);
            }
        } else if (stage_time < 16.8f) {
            current_act_name         = "ACT III: SKY FIREWORK BARRAGE & WAVE DANCE";
            solver.assembly_progress = 1.55f;
            solver.fountains_active  = true;
            solver.halo_swirl_active = false;
            solver.wave_dance_active = true;

            firework_cooldown -= dt;
            if (firework_cooldown <= 0.0f) {
                launchFirework();
                if (RNGf::proba(0.45f)) {
                    launchFirework();
                }
                firework_cooldown = RNGf::getRange(0.38f, 0.65f);
            }

            beat_cooldown -= dt;
            if (beat_cooldown <= 0.0f) {
                solver.addShockwave({solver.world_size.x * 0.5f, 165.0f}, 95.0f, 210.0f, 0.38f, sf::Color{255, 60, 80});
                beat_cooldown = 1.05f;
            }
        } else if (stage_time < 21.0f) {
            current_act_name         = "ACT III: COSMIC ORBITAL RIBBON & GRAND FINALE";
            solver.assembly_progress = 1.55f;
            solver.fountains_active  = false;
            solver.halo_swirl_active = true;
            solver.wave_dance_active = true;

            firework_cooldown -= dt;
            if (firework_cooldown <= 0.0f) {
                launchFirework();
                firework_cooldown = 0.65f;
            }
        } else if (stage_time < 24.2f) {
            current_act_name         = "ACT IV: GRANULAR SAND AVALANCHE & REBIRTH";
            solver.halo_swirl_active = false;
            solver.fountains_active  = false;
            solver.wave_dance_active = false;
            solver.crumble_active    = true;
            solver.crumble_progress  = (stage_time - 21.0f) * 0.85f;
        } else {
            ++cycle_count;
            solver.color_theme       = (solver.color_theme + 1) % 4;
            stage_time               = 1.0f;
            solver.assembly_progress = 0.0f;
            solver.crumble_active    = false;
            solver.crumble_progress  = 0.0f;
            solver.vortex_active     = true;
            solver.twin_vortex       = true;
            supernova_fired          = false;
            targets_assigned         = false;
        }

        updateFireworks(dt);
        solver.update(dt);
        updateColors();
    }
};


int main(int argc, char** argv)
{
    bool capture_preview = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--capture-preview") {
            capture_preview = true;
        }
    }

    Vec2u constexpr window_size{1600, 900};
    WindowContextHandler app("Thanks for Watching! - Verlet Physics End Screen", window_size, sf::Style::Default);
    RenderContext&       render_context = app.getRenderContext();
    if (capture_preview) {
        app.setFramerateLimit(0);
    }

    // Initialize multithreaded physics solver and renderer in 16:9 YouTube arena
    tp::ThreadPool thread_pool(15);
    Vec2i constexpr world_size{400, 225};
    PhysicSolver solver{world_size, thread_pool};
    Renderer     renderer(solver, thread_pool);

    float constexpr margin = 16.0f;
    auto constexpr zoom    = (window_size.y - margin) / static_cast<float>(world_size.y);
    render_context.setZoom(zoom);
    render_context.setFocus({world_size.x * 0.5f, world_size.y * 0.5f});

    sf::Font const    font{"res/roboto_regular.ttf"};
    EndScreenDirector director{solver, thread_pool, font};

    // Interactive Mouse & Keyboard Controls
    auto& ev = app.getEventManager();

    ev.addMousePressedCallback(sf::Mouse::Button::Left, [&](sfev::CstEv) {
        solver.mouse_repel = true;
        solver.mouse_pos   = app.getWorldMousePosition();
        solver.addShockwave(solver.mouse_pos, 75.0f, 250.0f, 0.75f, sf::Color{100, 230, 255});
    });
    ev.addMouseReleasedCallback(sf::Mouse::Button::Left, [&](sfev::CstEv) {
        solver.mouse_repel = false;
    });

    ev.addMousePressedCallback(sf::Mouse::Button::Right, [&](sfev::CstEv) {
        solver.mouse_attract = true;
        solver.mouse_pos     = app.getWorldMousePosition();
    });
    ev.addMouseReleasedCallback(sf::Mouse::Button::Right, [&](sfev::CstEv) {
        solver.mouse_attract = false;
    });

    ev.addKeyPressedCallback(sf::Keyboard::Key::Space, [&](sfev::CstEv) {
        director.paused = !director.paused;
    });

    ev.addKeyPressedCallback(sf::Keyboard::Key::F, [&](sfev::CstEv) {
        for (int i = 0; i < 3; ++i) {
            director.launchFirework();
        }
    });

    ev.addKeyPressedCallback(sf::Keyboard::Key::E, [&](sfev::CstEv) {
        director.triggerSupernovaBlast();
    });

    ev.addKeyPressedCallback(sf::Keyboard::Key::C, [&](sfev::CstEv) {
        if (director.stage_time < 21.0f && director.stage_time >= 5.6f) {
            director.lock_finale = false;
            director.stage_time  = 21.0f;
        } else {
            director.stage_time = 3.4f;
        }
    });

    ev.addKeyPressedCallback(sf::Keyboard::Key::L, [&](sfev::CstEv) {
        director.lock_finale = !director.lock_finale;
        if (director.lock_finale && director.stage_time < 5.6f) {
            if (!director.targets_assigned) {
                director.assignTargetsToParticles();
            }
            director.stage_time = 6.0f;
        }
    });

    ev.addKeyPressedCallback(sf::Keyboard::Key::T, [&](sfev::CstEv) {
        solver.color_theme = (solver.color_theme + 1) % 4;
    });

    ev.addKeyPressedCallback(sf::Keyboard::Key::H, [&](sfev::CstEv) {
        director.show_hud = !director.show_hud;
    });

    ev.addKeyPressedCallback(sf::Keyboard::Key::R, [&](sfev::CstEv) {
        director.resetShow();
    });

    uint32_t constexpr fps_cap = 60;
    int32_t target_fps         = fps_cap;
    ev.addKeyPressedCallback(sf::Keyboard::Key::S, [&](sfev::CstEv) {
        target_fps = target_fps ? 0 : fps_cap;
        app.setFramerateLimit(target_fps);
    });

    // Main loop
    float constexpr dt = 1.0f / static_cast<float>(fps_cap);
    AverageTimer physics_timer{fps_cap};
    AverageTimer render_timer{fps_cap};

    sf::Text hud_text{font, "", 16};
    hud_text.setFillColor(sf::Color{230, 235, 255, 220});
    hud_text.setOutlineColor(sf::Color{0, 0, 0, 200});
    hud_text.setOutlineThickness(1.5f);
    hud_text.setPosition({18.0f, 14.0f});

    while (app.run()) {
        solver.mouse_pos = app.getWorldMousePosition();

        physics_timer.start();
        director.update(dt);
        physics_timer.stop();

        render_timer.start();
        render_context.clear(sf::Color{5, 6, 14});
        renderer.render(render_context);
        render_timer.stop();

        if (director.show_hud) {
            const float        physics_ms = physics_timer.get();
            const float        render_ms  = render_timer.get();
            const float        frame_ms   = physics_ms + render_ms;
            std::ostringstream hud;
            hud << director.current_act_name << (director.lock_finale ? " [LOCKED]" : "") << "\n"
                << std::fixed << std::setprecision(2)
                << "Particles: " << solver.objects.size()
                << "  |  Physics: " << physics_ms << " ms"
                << "  |  Render: " << render_ms << " ms (" << static_cast<int>(1000.0f / std::max(1.0f, frame_ms)) << " FPS)\n"
                << "[L-Click] Shockwave Push  [R-Click] Vortex Pull  [F] Fireworks  [E] Supernova  [C] Crumble/Assemble  [T] Theme  [L] Lock  [R] Restart  [H] Hide HUD";
            hud_text.setString(hud.str());
            render_context.drawDirect(hud_text);
        }

        if (capture_preview) {
            uint32_t const frame_idx = static_cast<uint32_t>(std::round(director.stage_time * static_cast<float>(fps_cap)));
            if (frame_idx == 95) {
                render_context.saveScreenshot("images/act1_vortex.png");
            } else if (frame_idx == 195) {
                render_context.saveScreenshot("images/act1_supernova.png");
            } else if (frame_idx == 275) {
                render_context.saveScreenshot("images/act2_assembly.png");
            } else if (frame_idx == 480) {
                render_context.saveScreenshot("images/act3_waterfalls.png");
            } else if (frame_idx == 840) {
                render_context.saveScreenshot("images/act3_fireworks.png");
            } else if (frame_idx == 1120) {
                render_context.saveScreenshot("images/act3_halo.png");
            } else if (frame_idx == 1340) {
                render_context.saveScreenshot("images/act4_crumble.png");
                break;
            }
        }

        render_context.display();
    }

    return 0;
}
