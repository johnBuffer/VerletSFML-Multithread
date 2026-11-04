#pragma once
#include <SFML/Graphics.hpp>
#include "physics/physics.hpp"
#include "engine/window_context_handler.hpp"


struct Renderer
{
    PhysicSolver& solver;

    sf::VertexArray world_va;
    sf::VertexArray border_va;
    sf::VertexArray glow_va;
    sf::VertexArray objects_va;
    sf::VertexArray shockwave_va;
    sf::Texture     object_texture;
    sf::Texture     glow_texture;

    tp::ThreadPool& thread_pool;

    explicit
    Renderer(PhysicSolver& solver_, tp::ThreadPool& tp);

    void render(RenderContext& context);

    void initializeWorldVA();

    void initializeGlowTexture();

    void updateParticlesVA();

    void renderShockwaves(RenderContext& context);

    void renderHUD(RenderContext& context);
};
