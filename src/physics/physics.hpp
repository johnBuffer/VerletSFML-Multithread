#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "engine/common/color_utils.hpp"
#include "engine/common/index_vector.hpp"
#include "engine/common/math.hpp"
#include "engine/common/slicer.hpp"
#include "engine/common/utils.hpp"
#include "thread_pool/thread_pool.hpp"

#include "collision_grid.hpp"
#include "physic_object.hpp"


struct Shockwave
{
    Vec2f     center{0.0f, 0.0f};
    float     radius     = 0.0f;
    float     max_radius = 180.0f;
    float     speed      = 220.0f;
    float     strength   = 0.55f;
    float     thickness  = 14.0f;
    sf::Color color      = sf::Color::White;
};


struct PhysicSolver
{
    CIVector<PhysicObject> objects;
    CollisionGrid          grid;
    Vec2f                  world_size;
    Vec2f                  gravity{0.0f, 185.0f};
    uint32_t               sub_steps;
    tp::ThreadPool&        thread_pool;

    // Choreography & field states
    float                  sim_time          = 0.0f;
    float                  assembly_progress = 0.0f;
    bool                   crumble_active    = false;
    float                  crumble_progress  = 0.0f;
    bool                   vortex_active     = false;
    bool                   twin_vortex       = false;
    float                  vortex_strength   = 1.0f;
    bool                   fountains_active  = false;
    bool                   halo_swirl_active = false;
    bool                   wave_dance_active = false;
    uint32_t               color_theme       = 0;

    // Interactive mouse forces
    bool                   mouse_repel       = false;
    bool                   mouse_attract     = false;
    Vec2f                  mouse_pos{0.0f, 0.0f};

    std::vector<Shockwave> shockwaves;

    PhysicSolver(Vec2i const size, tp::ThreadPool& tp)
        : grid{size.x, size.y}
        , world_size{to<float>(size.x), to<float>(size.y)}
        , sub_steps{8}
        , thread_pool{tp}
    {
        grid.clear();
    }

    void addShockwave(Vec2f const center, float const max_r, float const speed, float const strength, sf::Color const col = sf::Color::White)
    {
        Shockwave sw;
        sw.center     = center;
        sw.radius     = 1.0f;
        sw.max_radius = max_r;
        sw.speed      = speed;
        sw.strength   = strength;
        sw.thickness  = 16.0f;
        sw.color      = col;
        shockwaves.push_back(sw);
    }

    // Checks if two atoms are colliding and if so create a new contact
    void solveContact(uint32_t const atom_1_idx, uint32_t const atom_2_idx)
    {
        constexpr float response_coef = 0.95f;
        constexpr float eps           = 0.0001f;
        PhysicObject&   obj_1         = objects.data[atom_1_idx];
        PhysicObject&   obj_2         = objects.data[atom_2_idx];
        const Vec2f     o2_o1         = obj_1.position - obj_2.position;
        const float     dist2         = o2_o1.x * o2_o1.x + o2_o1.y * o2_o1.y;
        if (dist2 < 1.0f && dist2 > eps) {
            const float dist    = std::sqrt(dist2);
            const float delta   = response_coef * 0.5f * (1.0f - dist);
            const Vec2f col_vec = (o2_o1 / dist) * delta;
            obj_1.position += col_vec;
            obj_2.position -= col_vec;
        }
    }

    void checkAtomCellCollisions(uint32_t const atom_idx, const CollisionCell& c)
    {
        for (uint32_t i{0}; i < c.objects_count; ++i) {
            solveContact(atom_idx, c.objects[i]);
        }
    }

    void processCell(const CollisionCell& c, uint32_t const index)
    {
        for (uint32_t i{0}; i < c.objects_count; ++i) {
            const uint32_t atom_idx = c.objects[i];
            checkAtomCellCollisions(atom_idx, grid.data[index]);
            checkAtomCellCollisions(atom_idx, grid.data[index + 1]);
            checkAtomCellCollisions(atom_idx, grid.data[index + grid.height - 1]);
            checkAtomCellCollisions(atom_idx, grid.data[index + grid.height]);
            checkAtomCellCollisions(atom_idx, grid.data[index + grid.height + 1]);
            // Double checks
            checkAtomCellCollisions(atom_idx, grid.data[index - 1]);
            checkAtomCellCollisions(atom_idx, grid.data[index - grid.height - 1]);
            checkAtomCellCollisions(atom_idx, grid.data[index - grid.height]);
            checkAtomCellCollisions(atom_idx, grid.data[index - grid.height + 1]);
        }
    }

    void solveColumnCollisionThread(Vec2u const slice)
    {
        thread_pool.addTask([this, slice] {
            auto const height = static_cast<uint32_t>(grid.height);
            for (uint32_t x{slice.x}; x < slice.y; ++x) {
                uint32_t const column = x * height;
                for (uint32_t y{0}; y < height; ++y) {
                    uint32_t const idx = column + y;
                    processCell(grid.data[idx], idx);
                }
            }
        });
    }

    // Find colliding atoms
    void solveCollisions()
    {
        size_t const thread_count{thread_pool.m_thread_count};
        Slicer const slicer{static_cast<size_t>(grid.width), 2 * thread_count};
        // First collision pass
        for (uint32_t i{0}; i < thread_count; ++i) {
            solveColumnCollisionThread(slicer.getSlice(2 * i));
        }
        if (slicer.remaining) {
            solveColumnCollisionThread(slicer.getRemainingSlice());
        }
        thread_pool.waitForCompletion();
        // Second collision pass
        for (uint32_t i{0}; i < thread_count; ++i) {
            solveColumnCollisionThread(slicer.getSlice(2 * i + 1));
        }
        thread_pool.waitForCompletion();
    }

    // Add a new object to the solver
    uint64_t createObject(Vec2f pos)
    {
        constexpr float margin = 2.5f;
        pos.x                  = std::clamp(pos.x, margin, world_size.x - margin);
        pos.y                  = std::clamp(pos.y, margin, world_size.y - margin);
        return objects.emplace_back(pos);
    }

    void update(float const dt)
    {
        sim_time += dt;

        // Advance expanding shockwaves once per frame
        for (auto& sw : shockwaves) {
            sw.radius += sw.speed * dt;
        }
        shockwaves.erase(
            std::remove_if(shockwaves.begin(), shockwaves.end(), [](Shockwave const& sw) {
                return sw.radius > sw.max_radius;
            }),
            shockwaves.end()
        );

        // Perform the sub steps
        const float sub_dt = dt / static_cast<float>(sub_steps);
        for (uint32_t i(sub_steps); i--;) {
            updateGrid();
            solveCollisions();
            updateObjectsMulti(sub_dt);
        }
    }

    void updateGrid()
    {
        for (PhysicObject const& obj : objects.data) {
            grid.data[obj.grid_cell_idx].objects_count = 0;
        }
        int32_t         i{0};
        constexpr float margin = 2.5f;
        for (PhysicObject& obj : objects.data) {
            obj.position.x    = std::clamp(obj.position.x, margin, world_size.x - margin);
            obj.position.y    = std::clamp(obj.position.y, margin, world_size.y - margin);
            int32_t const idx = grid.getIndex(obj.position);
            obj.grid_cell_idx = idx;
            grid.data[idx].addAtom(static_cast<uint32_t>(i));
            ++i;
        }
    }

    [[nodiscard]]
    Vec2f computeAnimatedTarget(PhysicObject const& obj) const
    {
        Vec2f target = obj.home_position;
        switch (obj.role) {
            case ParticleRole::TopText: {
                target.y += std::sin(sim_time * 3.2f - obj.home_position.x * 0.035f) * 1.1f;
                if (wave_dance_active) {
                    float const wave_x = std::fmod(sim_time * 105.0f, world_size.x + 120.0f) - 60.0f;
                    target.y -= Math::gaussian(obj.home_position.x, 4.2f, wave_x, 18.0f);
                }
                break;
            }
            case ParticleRole::BottomText: {
                target.y += std::sin(sim_time * 3.8f - obj.home_position.x * 0.040f + 1.1f) * 1.4f;
                if (wave_dance_active) {
                    float const wave_x = std::fmod(sim_time * 115.0f + 160.0f, world_size.x + 120.0f) - 60.0f;
                    target.y -= Math::gaussian(obj.home_position.x, 5.5f, wave_x, 20.0f);
                }
                break;
            }
            case ParticleRole::PlayButton:
            case ParticleRole::PlayTriangle: {
                Vec2f const center{world_size.x * 0.5f, 165.0f};
                float const beat   = Math::pow(0.5f + 0.5f * std::sin(sim_time * 6.0f), 4);
                target.y -= 1.8f * beat;
                break;
            }
            case ParticleRole::StarIcon: {
                Vec2f const center{90.0f, 165.0f};
                float const angle = 0.14f * std::sin(sim_time * 3.2f);
                target            = center + MathVec2::rotate(obj.home_position - center, angle);
                break;
            }
            case ParticleRole::HeartIcon: {
                Vec2f const center{310.0f, 165.0f};
                float const phase = std::fmod(sim_time * 2.2f, 2.0f);
                float const b1    = Math::gaussian(phase, 1.0f, 0.35f, 0.12f);
                float const b2    = Math::gaussian(phase, 0.65f, 0.65f, 0.14f);
                target.y -= 2.2f * (b1 + b2);
                break;
            }
            default:
                break;
        }
        return target;
    }

    void updateObjectsMulti(float const dt)
    {
        // Bellagio-style pulsing fountain nozzles at 4 bottom positions
        float const geyser_pulse_1 = 0.5f + 0.5f * std::sin(sim_time * 3.6f);
        float const geyser_pulse_2 = 0.5f + 0.5f * std::sin(sim_time * 3.6f + 1.8f);
        float const side_arch_l    = 0.36f + 0.12f * std::sin(sim_time * 2.4f);
        float const side_arch_r    = -0.36f + 0.12f * std::cos(sim_time * 2.4f);

        thread_pool.dispatch(static_cast<uint32_t>(objects.size()), [&](uint32_t const start, uint32_t const end) {
            for (uint32_t i{start}; i < end; ++i) {
                PhysicObject& obj = objects.data[i];

                float local_assemble = 0.0f;
                if (obj.has_home && assembly_progress > 0.0f) {
                    float const norm_x = obj.home_position.x / world_size.x;
                    local_assemble     = std::clamp((assembly_progress - norm_x * 0.45f) / 0.45f, 0.0f, 1.0f);
                    if (crumble_active) {
                        float const norm_y       = obj.home_position.y / world_size.y;
                        float const crumble_wave = (crumble_progress - (1.0f - norm_y) * 0.30f - norm_x * 0.25f) / 0.20f;
                        if (crumble_wave >= 0.5f) {
                            local_assemble = 0.0f;
                        } else if (crumble_wave > 0.0f) {
                            local_assemble *= (1.0f - crumble_wave * 2.0f);
                        }
                    }
                }

                // 1. Shockwave impulses
                for (Shockwave const& sw : shockwaves) {
                    Vec2f const d     = obj.position - sw.center;
                    float const dist2 = MathVec2::length2(d);
                    float const min_r = std::max(0.0f, sw.radius - sw.thickness);
                    float const max_r = sw.radius + sw.thickness;
                    if (dist2 > min_r * min_r && dist2 < max_r * max_r && dist2 > 0.01f) {
                        float const dist   = std::sqrt(dist2);
                        float const factor = 1.0f - std::abs(dist - sw.radius) / sw.thickness;
                        if (factor > 0.0f) {
                            float const role_scale = (local_assemble > 0.5f) ? 0.25f : 1.0f;
                            Vec2f const impulse    = (d / dist) * (sw.strength * factor * role_scale * 0.16f);
                            obj.addVelocity(impulse);
                            obj.glow = std::min(1.0f, obj.glow + 0.35f * factor);
                        }
                    }
                }

                // 2. Interactive mouse forces
                if (mouse_repel || mouse_attract) {
                    Vec2f const to_mouse = mouse_pos - obj.position;
                    float const d2       = MathVec2::length2(to_mouse);
                    constexpr float rad  = 52.0f;
                    if (d2 < rad * rad && d2 > 0.01f) {
                        float const d    = std::sqrt(d2);
                        float const fall = 1.0f - d / rad;
                        Vec2f const dir  = to_mouse / d;
                        if (mouse_repel) {
                            obj.addVelocity(-dir * (0.20f * fall));
                            obj.glow = std::min(1.0f, obj.glow + 0.30f * fall);
                        } else if (mouse_attract) {
                            Vec2f const tang = MathVec2::normal(dir);
                            obj.addVelocity((dir * 0.12f + tang * 0.08f) * fall);
                            obj.glow = std::min(1.0f, obj.glow + 0.25f * fall);
                        }
                    }
                }

                // 3. Target crystal assembly forces vs free fluid choreography
                if (local_assemble > 0.001f) {
                    Vec2f const target    = computeAnimatedTarget(obj);
                    Vec2f const to_target = target - obj.position;
                    float const dist2     = MathVec2::length2(to_target);
                    float const dist      = std::sqrt(dist2);
                    if (dist > 0.0001f) {
                        Vec2f const dir         = to_target / dist;
                        float const max_pull    = 0.76f * local_assemble;
                        float const pull_speed  = std::min(dist * (0.18f * local_assemble), max_pull);
                        Vec2f const desired_vel = dir * pull_speed;
                        Vec2f const cur_vel     = obj.position - obj.last_position;
                        float const cur_spd2    = MathVec2::length2(cur_vel);
                        float const blend       = (cur_spd2 > 0.14f && dist < 7.0f) ? 0.07f : ((dist < 2.5f) ? (0.38f * local_assemble) : (0.15f * local_assemble));
                        Vec2f const next_vel    = cur_vel + (desired_vel - cur_vel) * blend;
                        obj.last_position       = obj.position - next_vel;
                    } else {
                        obj.stop();
                    }
                } else {
                    // Free fluid / pre-assembly / crumbled sand forces
                    if (vortex_active) {
                        if (twin_vortex) {
                            Vec2f const c1{world_size.x * 0.30f, world_size.y * 0.50f};
                            Vec2f const c2{world_size.x * 0.70f, world_size.y * 0.50f};
                            bool const  use_left = (obj.position.x < world_size.x * 0.5f);
                            Vec2f const center   = use_left ? c1 : c2;
                            float const spin_dir = use_left ? 1.0f : -1.0f;
                            Vec2f const to_c     = center - obj.position;
                            float const d        = std::sqrt(MathVec2::length2(to_c) + 1.0f);
                            Vec2f const radial   = to_c / d;
                            Vec2f const tang     = MathVec2::normal(radial) * spin_dir;
                            Vec2f const desired  = (tang * 0.56f + radial * std::min(d * 0.014f, 0.28f)) * vortex_strength;
                            Vec2f const cur_vel  = obj.position - obj.last_position;
                            obj.last_position    = obj.position - (cur_vel + (desired - cur_vel) * 0.05f);
                        } else {
                            Vec2f const center{world_size.x * 0.50f, world_size.y * 0.50f};
                            Vec2f const to_c    = center - obj.position;
                            float const d       = std::sqrt(MathVec2::length2(to_c) + 1.0f);
                            Vec2f const radial  = to_c / d;
                            Vec2f const tang    = MathVec2::normal(radial);
                            Vec2f const desired = (tang * 0.65f + radial * std::min(d * 0.020f, 0.38f)) * vortex_strength;
                            Vec2f const cur_vel = obj.position - obj.last_position;
                            obj.last_position   = obj.position - (cur_vel + (desired - cur_vel) * 0.06f);
                        }
                    } else if (halo_swirl_active && obj.role != ParticleRole::Firework) {
                        // Smooth figure-8 / elliptical orbital ribbon inside the arena (away from walls!)
                        Vec2f const center{world_size.x * 0.50f, world_size.y * 0.52f};
                        Vec2f const rel{(obj.position.x - center.x) / (world_size.x * 0.42f), (obj.position.y - center.y) / (world_size.y * 0.40f)};
                        float const r      = std::sqrt(rel.x * rel.x + rel.y * rel.y + 0.001f);
                        // Inward unit vector toward center
                        Vec2f const inward = Vec2f{-rel.x / r, -rel.y / r};
                        Vec2f const tang   = Vec2f{-rel.y / r, rel.x / r * 0.62f};
                        // Target orbit at r = 0.86 (pull inward when r > 0.86, push outward when r < 0.86)
                        float const pull_in = (r - 0.86f) * 0.42f;
                        Vec2f const desired = tang * 0.48f + inward * pull_in;
                        Vec2f const cur_vel = obj.position - obj.last_position;
                        obj.last_position   = obj.position - (cur_vel + (desired - cur_vel) * 0.045f);
                    } else if (fountains_active && obj.role != ParticleRole::Firework) {
                        // Gentle sloshing wave in bottom ocean + 4 true-parabolic Bellagio fountain jets
                        if (obj.position.y > world_size.y - 28.0f) {
                            float const wave_vx = 0.14f * std::sin(sim_time * 2.8f + obj.position.x * 0.03f);
                            Vec2f const cur_vel = obj.position - obj.last_position;
                            obj.last_position.x = obj.position.x - (cur_vel.x + (wave_vx - cur_vel.x) * 0.04f);

                            // Outer sweeping arches at x=26 and x=374 that peak around y=40 and rain over the text
                            if (std::abs(obj.position.x - 26.0f) < 8.0f && geyser_pulse_1 > 0.30f) {
                                Vec2f const jet_v{0.20f + 0.08f * std::sin(sim_time * 2.4f), -0.54f * geyser_pulse_1};
                                obj.last_position = obj.position - (cur_vel + (jet_v - cur_vel) * 0.15f);
                                obj.glow          = std::min(1.0f, obj.glow + 0.06f);
                            } else if (std::abs(obj.position.x - (world_size.x - 26.0f)) < 8.0f && geyser_pulse_1 > 0.30f) {
                                Vec2f const jet_v{-0.20f + 0.08f * std::cos(sim_time * 2.4f), -0.54f * geyser_pulse_1};
                                obj.last_position = obj.position - (cur_vel + (jet_v - cur_vel) * 0.15f);
                                obj.glow          = std::min(1.0f, obj.glow + 0.06f);
                            } else if (std::abs(obj.position.x - 146.0f) < 7.0f && geyser_pulse_2 > 0.35f) {
                                Vec2f const jet_v{-0.08f * std::sin(sim_time * 4.0f), -0.46f * geyser_pulse_2};
                                obj.last_position = obj.position - (cur_vel + (jet_v - cur_vel) * 0.14f);
                                obj.glow          = std::min(1.0f, obj.glow + 0.06f);
                            } else if (std::abs(obj.position.x - 254.0f) < 7.0f && geyser_pulse_2 > 0.35f) {
                                Vec2f const jet_v{0.08f * std::sin(sim_time * 4.0f), -0.46f * geyser_pulse_2};
                                obj.last_position = obj.position - (cur_vel + (jet_v - cur_vel) * 0.14f);
                                obj.glow          = std::min(1.0f, obj.glow + 0.06f);
                            }
                        }
                    }

                    // Realistic air drag on firework sparks and high-speed fluid
                    if (obj.role == ParticleRole::Firework && obj.timer < 1.15f) {
                        Vec2f const cur_vel = obj.position - obj.last_position;
                        obj.last_position   = obj.position - cur_vel * 0.985f;
                    } else {
                        Vec2f const cur_vel = obj.position - obj.last_position;
                        if (MathVec2::length2(cur_vel) > 0.09f) {
                            obj.last_position = obj.position - cur_vel * 0.992f;
                        }
                    }

                    // Soft wall cushion on top/left/right so particles never pack onto a 0-thickness boundary line
                    constexpr float wall_zone = 9.0f;
                    if (obj.position.x < wall_zone) {
                        obj.addVelocity({0.018f * (1.0f - obj.position.x / wall_zone), 0.0f});
                    } else if (obj.position.x > world_size.x - wall_zone) {
                        obj.addVelocity({-0.018f * (1.0f - (world_size.x - obj.position.x) / wall_zone), 0.0f});
                    }
                    if (obj.position.y < wall_zone) {
                        obj.addVelocity({0.0f, 0.025f * (1.0f - obj.position.y / wall_zone)});
                    }
                }

                // Clamp per-substep speed for rock-solid collision stability
                Vec2f const vel               = obj.position - obj.last_position;
                float const spd2              = MathVec2::length2(vel);
                constexpr float max_sub_speed = 0.80f;
                if (spd2 > max_sub_speed * max_sub_speed) {
                    float const spd   = std::sqrt(spd2);
                    obj.last_position = obj.position - (vel / spd) * max_sub_speed;
                }

                // Apply PBD Verlet integration (fireworks experience lighter gravity so embers float)
                float const grav_scale = (vortex_active || halo_swirl_active)
                    ? 0.0f
                    : ((obj.role == ParticleRole::Firework) ? 0.35f : (1.0f - local_assemble));
                obj.update(dt, gravity * grav_scale);

                // Apply boundaries constraints with velocity damping on wall contact
                constexpr float margin = 2.5f;
                if (obj.position.x < margin) {
                    obj.position.x      = margin;
                    obj.last_position.x = margin;
                } else if (obj.position.x > world_size.x - margin) {
                    obj.position.x      = world_size.x - margin;
                    obj.last_position.x = world_size.x - margin;
                }
                if (obj.position.y < margin) {
                    obj.position.y      = margin;
                    obj.last_position.y = margin;
                } else if (obj.position.y > world_size.y - margin) {
                    obj.position.y      = world_size.y - margin;
                    obj.last_position.y = world_size.y - margin;
                }
            }
        });
    }
};
