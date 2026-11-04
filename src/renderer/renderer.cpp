#include "renderer.hpp"
#include <cmath>


Renderer::Renderer(PhysicSolver& solver_, tp::ThreadPool& tp)
    : solver{solver_}
    , world_va{sf::PrimitiveType::Triangles, 6}
    , border_va{sf::PrimitiveType::TriangleStrip, 10}
    , glow_va{sf::PrimitiveType::Triangles}
    , objects_va{sf::PrimitiveType::Triangles}
    , shockwave_va{sf::PrimitiveType::TriangleStrip}
    , object_texture{"res/circle.png"}
    , thread_pool{tp}
{
    initializeWorldVA();
    initializeGlowTexture();

    [[maybe_unused]] const bool generated_mipmap = object_texture.generateMipmap();
    object_texture.setSmooth(true);
}

void Renderer::initializeGlowTexture()
{
    constexpr uint32_t tex_size = 128;
    sf::Image          img{{tex_size, tex_size}, sf::Color::Transparent};
    const float        center = static_cast<float>(tex_size) * 0.5f;
    for (uint32_t y{0}; y < tex_size; ++y) {
        for (uint32_t x{0}; x < tex_size; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f - center) / center;
            const float dy = (static_cast<float>(y) + 0.5f - center) / center;
            const float r2 = dx * dx + dy * dy;
            if (r2 < 1.0f) {
                const float falloff = (1.0f - r2) * (1.0f - r2) * (1.0f - r2);
                const auto  a       = static_cast<uint8_t>(std::clamp(falloff * 255.0f, 0.0f, 255.0f));
                img.setPixel({x, y}, sf::Color{255, 255, 255, a});
            }
        }
    }
    [[maybe_unused]] const bool loaded = glow_texture.loadFromImage(img);
    glow_texture.setSmooth(true);
}

void Renderer::render(RenderContext& context)
{
    renderHUD(context);
    context.draw(world_va);
    context.draw(border_va);

    updateParticlesVA();

    // 1. Soft Gaussian additive neon bloom pass (underneath crisp particles)
    sf::RenderStates glow_states;
    glow_states.texture   = &glow_texture;
    glow_states.blendMode = sf::BlendAdd;
    context.draw(glow_va, glow_states);

    // 2. Crisp physical Verlet particles pass
    sf::RenderStates states;
    states.texture = &object_texture;
    context.draw(objects_va, states);

    // 3. Expanding shockwave rings
    renderShockwaves(context);
}

void Renderer::initializeWorldVA()
{
    const sf::Vector2f p0{0.0f, 0.0f};
    const sf::Vector2f p1{solver.world_size.x, 0.0f};
    const sf::Vector2f p2{solver.world_size.x, solver.world_size.y};
    const sf::Vector2f p3{0.0f, solver.world_size.y};

    world_va[0].position = p0;
    world_va[1].position = p1;
    world_va[2].position = p2;
    world_va[3].position = p0;
    world_va[4].position = p2;
    world_va[5].position = p3;

    const sf::Color top_color{8, 10, 22};
    const sf::Color bottom_color{16, 12, 32};
    world_va[0].color = top_color;
    world_va[1].color = top_color;
    world_va[2].color = bottom_color;
    world_va[3].color = top_color;
    world_va[4].color = bottom_color;
    world_va[5].color = bottom_color;

    // Subtle neon frame around the world arena
    const float b = 1.4f;
    const sf::Vector2f inner[5] = {p0, p1, p2, p3, p0};
    const sf::Vector2f outer[5] = {
        {-b, -b},
        {solver.world_size.x + b, -b},
        {solver.world_size.x + b, solver.world_size.y + b},
        {-b, solver.world_size.y + b},
        {-b, -b}
    };
    const sf::Color inner_col{70, 140, 255, 110};
    const sf::Color outer_col{70, 140, 255, 0};
    for (std::size_t i = 0; i < 5; ++i) {
        border_va[2 * i].position     = inner[i];
        border_va[2 * i].color        = inner_col;
        border_va[2 * i + 1].position = outer[i];
        border_va[2 * i + 1].color    = outer_col;
    }
}

void Renderer::updateParticlesVA()
{
    const uint32_t count = to<uint32_t>(solver.objects.size());
    objects_va.resize(count * 6);
    glow_va.resize(count * 6);

    const float        obj_tex_size  = 1024.0f;
    const float        glow_tex_size = 128.0f;
    const float        radius        = 0.52f;
    const sf::Vector2f t0{0.0f, 0.0f};
    const sf::Vector2f t1{obj_tex_size, 0.0f};
    const sf::Vector2f t2{obj_tex_size, obj_tex_size};
    const sf::Vector2f t3{0.0f, obj_tex_size};

    const sf::Vector2f gt0{0.0f, 0.0f};
    const sf::Vector2f gt1{glow_tex_size, 0.0f};
    const sf::Vector2f gt2{glow_tex_size, glow_tex_size};
    const sf::Vector2f gt3{0.0f, glow_tex_size};

    thread_pool.dispatch(count, [&](uint32_t start, uint32_t end) {
        for (uint32_t i{start}; i < end; ++i) {
            const PhysicObject& object = solver.objects.data[i];
            const uint32_t      idx    = i * 6;
            const Vec2f         pos    = object.position;
            const sf::Color     color  = object.color;

            const Vec2f p0 = pos + Vec2f{-radius, -radius};
            const Vec2f p1 = pos + Vec2f{ radius, -radius};
            const Vec2f p2 = pos + Vec2f{ radius,  radius};
            const Vec2f p3 = pos + Vec2f{-radius,  radius};

            objects_va[idx + 0].position = p0;
            objects_va[idx + 1].position = p1;
            objects_va[idx + 2].position = p2;
            objects_va[idx + 3].position = p0;
            objects_va[idx + 4].position = p2;
            objects_va[idx + 5].position = p3;

            objects_va[idx + 0].texCoords = t0;
            objects_va[idx + 1].texCoords = t1;
            objects_va[idx + 2].texCoords = t2;
            objects_va[idx + 3].texCoords = t0;
            objects_va[idx + 4].texCoords = t2;
            objects_va[idx + 5].texCoords = t3;

            objects_va[idx + 0].color = color;
            objects_va[idx + 1].color = color;
            objects_va[idx + 2].color = color;
            objects_va[idx + 3].color = color;
            objects_va[idx + 4].color = color;
            objects_va[idx + 5].color = color;

            // Smooth Gaussian glow quad
            const Vec2f   vel      = object.position - object.last_position;
            const float   speed    = MathVec2::length(vel);
            const float   glow_rad = 1.6f + object.glow * 1.4f + std::min(speed * 1.6f, 1.2f);
            const uint8_t alpha    = static_cast<uint8_t>(std::clamp(14.0f + object.glow * 38.0f + speed * 32.0f, 10.0f, 80.0f));
            const sf::Color g_col{color.r, color.g, color.b, alpha};

            const Vec2f tail_offset = (speed > 0.05f) ? (-vel * 2.0f) : Vec2f{0.0f, 0.0f};
            const Vec2f g_center    = pos + tail_offset * 0.5f;
            const Vec2f gp0         = g_center + Vec2f{-glow_rad, -glow_rad};
            const Vec2f gp1         = g_center + Vec2f{ glow_rad, -glow_rad};
            const Vec2f gp2         = g_center + Vec2f{ glow_rad,  glow_rad};
            const Vec2f gp3         = g_center + Vec2f{-glow_rad,  glow_rad};

            glow_va[idx + 0].position = gp0;
            glow_va[idx + 1].position = gp1;
            glow_va[idx + 2].position = gp2;
            glow_va[idx + 3].position = gp0;
            glow_va[idx + 4].position = gp2;
            glow_va[idx + 5].position = gp3;

            glow_va[idx + 0].texCoords = gt0;
            glow_va[idx + 1].texCoords = gt1;
            glow_va[idx + 2].texCoords = gt2;
            glow_va[idx + 3].texCoords = gt0;
            glow_va[idx + 4].texCoords = gt2;
            glow_va[idx + 5].texCoords = gt3;

            glow_va[idx + 0].color = g_col;
            glow_va[idx + 1].color = g_col;
            glow_va[idx + 2].color = g_col;
            glow_va[idx + 3].color = g_col;
            glow_va[idx + 4].color = g_col;
            glow_va[idx + 5].color = g_col;
        }
    });
}

void Renderer::renderShockwaves(RenderContext& context)
{
    if (solver.shockwaves.empty()) {
        return;
    }
    constexpr uint32_t segments = 64;
    sf::RenderStates   states;
    states.blendMode = sf::BlendAdd;

    for (Shockwave const& sw : solver.shockwaves) {
        float const life_ratio = std::clamp(1.0f - sw.radius / sw.max_radius, 0.0f, 1.0f);
        auto const  alpha      = static_cast<uint8_t>(life_ratio * life_ratio * 120.0f);
        if (alpha == 0) {
            continue;
        }
        shockwave_va.resize((segments + 1) * 2);
        float const r_in  = std::max(0.0f, sw.radius - sw.thickness * 0.45f);
        float const r_out = sw.radius + sw.thickness * 0.45f;
        sf::Color const ring_col{sw.color.r, sw.color.g, sw.color.b, alpha};
        for (uint32_t s{0}; s <= segments; ++s) {
            float const angle = (static_cast<float>(s) / static_cast<float>(segments)) * Math::TwoPI;
            Vec2f const dir{std::cos(angle), std::sin(angle)};
            shockwave_va[2 * s].position     = sw.center + dir * r_in;
            shockwave_va[2 * s].color        = ring_col;
            shockwave_va[2 * s + 1].position = sw.center + dir * r_out;
            shockwave_va[2 * s + 1].color    = sf::Color{sw.color.r, sw.color.g, sw.color.b, 0};
        }
        context.draw(shockwave_va, states);
    }
}

void Renderer::renderHUD(RenderContext&)
{
}
