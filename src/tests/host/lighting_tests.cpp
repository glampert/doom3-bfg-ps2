// ================================================================================================
// File: lighting_tests.cpp
// Brief: Check the light cook against id's rules and analytic answers: the material expression
// grammar and tables, light materials and coverage, .map entities, render lights with their
// projections, bounds and classes, a light's value at a point, lightmaps baked over a small
// scene (intensity, chroma, shadows, pages, per-vertex light for alpha-tested surfaces), chroma
// subdivision, and static
// func_static models merged into the areas they stand in.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/entity_defs.h"
#include "assets/gui_refs.h"
#include "assets/light.h"
#include "assets/lightmap.h"
#include "assets/map_entities.h"
#include "assets/material.h"
#include "assets/static_models.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace
{

using namespace assets;

static bool Check(bool passed, const char * name)
{
    if (!passed)
    {
        std::fprintf(stderr, "FAIL: %s\n", name);
    }

    return passed;
}

static bool Near(float a, float b, float tolerance)
{
    return std::fabs(a - b) <= tolerance;
}

static float Evaluate(const char * text, const ExpressionInputs & inputs = {})
{
    MaterialExpression expression;
    std::string error;

    if (!ParseMaterialExpression(text, expression, error))
    {
        std::fprintf(stderr, "expression '%s': %s\n", text, error.c_str());
        return -12345.0f;
    }

    return EvaluateExpression(expression, inputs);
}

// ------------------------------------------------------------------------------------------------
// Expressions and materials
// ------------------------------------------------------------------------------------------------

static bool Expressions()
{
    ExpressionInputs inputs;
    inputs.parms[0] = 0.5f;
    inputs.parms[7] = 2.0f;
    inputs.time = 0.25f;

    // id's priorities (* / % over + - over comparisons over && ||), each level right-associative.
    bool passed = Evaluate("1 + 2 * 3") == 7.0f && Evaluate("( 1 + 2 ) * 3") == 9.0f && Evaluate("1 - 2 - 3") == 2.0f &&
                  Evaluate("8 / 4 / 2") == 4.0f && Evaluate("7 % 4") == 3.0f && Evaluate("-2 * 3") == -6.0f;
    passed = passed && Evaluate("parm0 * 4", inputs) == 2.0f && Evaluate("Parm7 == 2", inputs) == 1.0f && Evaluate("parm7 != 2", inputs) == 0.0f &&
             Evaluate("1 < 2 && 3 >= 3") == 1.0f && Evaluate("0 || 0") == 0.0f && Evaluate("time*4", inputs) == 1.0f &&
             Evaluate("fragmentPrograms") == 1.0f;

    // Tables, as idDeclTable looks them up: interpolated and wrapping, snapped, clamped.
    MaterialTables tables;
    std::map<std::string, MaterialInfo> materials;
    std::string error;
    passed = passed && ScanMaterials("table ramp { { 0, 1 } } table steps { snap { 0, 10, 20, 30 } } table edge { clamp { 2, 4, 6 } }", materials,
                                     error, &tables) &&
             tables.size() == 3 && tables["ramp"].values.size() == 3;
    inputs.tables = &tables;
    passed = passed && Near(Evaluate("ramp[ 0.25 ]", inputs), 0.5f, 1e-6f) && Near(Evaluate("ramp[ 1.25 ]", inputs), 0.5f, 1e-6f) &&
             Evaluate("steps[ 0.6 ]", inputs) == 20.0f && Evaluate("edge[ -1 ]", inputs) == 2.0f && Evaluate("edge[ 5 ]", inputs) == 6.0f &&
             Evaluate("missing[ 0 ]", inputs) == 1.0f;

    MaterialExpression expression;
    passed = passed && ParseMaterialExpression("sintable[ time * parm3 ] * parm0", expression, error) &&
             ExpressionReads(expression) == (kExpressionReadsTime | kExpressionReadsParms | kExpressionReadsTables);
    passed = passed && !ParseMaterialExpression("1 +", expression, error) && !ParseMaterialExpression("( 1", expression, error) &&
             !ParseMaterialExpression("bogus", expression, error) && !ParseMaterialExpression("1 2", expression, error);
    return Check(passed, "material expressions follow id's grammar, priorities and tables");
}

static bool LightMaterials()
{
    static constexpr const char * kText = R"(
lights/round
{
    lightFalloffImage makeintensity( lights/squarelight1a.tga )
    {
        forceHighQuality
        map lights/round.tga
        colored
        zeroClamp
    }
}
lights/pulse
{
    { if ( parm7 == 0 )
        map lights/a.tga
        red ( sintable[ time ] ) * Parm0
        green 0.5
        blue parm2
    }
    {
        map lights/b.tga
        rgb 0.25
        translate time , 0
    }
}
fogs/thick { fogLight noShadows { map _fog rgb 1 } }
textures/glass { { blend blend map textures/glass.tga } }
textures/wall { diffusemap textures/wall.tga }
textures/grate { { blend diffusemap map textures/grate.tga alphatest 0.5 } }
textures/shadowed { translucent forceShadows { blend add map x.tga } }
textures/sky { noShadows { map sky.tga } }
textures/filter { { blend gl_dst_color , gl_zero map f.tga } }
textures/opaque { { blend gl_one , gl_zero map o.tga } }
textures/next { { map n.tga alpha parm4
} }
)";
    std::map<std::string, MaterialInfo> materials;
    std::string error;
    bool passed = ScanMaterials(kText, materials, error) && materials.size() == 11;

    if (!passed)
    {
        std::fprintf(stderr, "scan: %s\n", error.c_str());
        return Check(false, "light materials and coverage scan as id reads them");
    }

    const MaterialInfo & round = materials["lights/round"];
    passed = round.lightFalloffImage == "makeintensity(lights/squarelight1a.tga)" && round.stages.size() == 1 && round.stages[0].zeroClamp &&
             round.stages[0].map == "lights/round.tga" && round.expressionError.empty();

    RenderLight light;
    light.parms = { 0.25f, 0.5f, 0.75f, 1.0f };
    const std::vector<LightStageColor> colors = EvaluateLightStages(round, light, nullptr, 3.0f);
    passed = passed && colors.size() == 1 && colors[0].zeroClamp && Near(colors[0].color[0], 0.75f, 1e-6f) && Near(colors[0].color[2], 2.25f, 1e-6f);

    // A stage whose condition fails is skipped; the other draws with its constant colour.
    const MaterialInfo & pulse = materials["lights/pulse"];
    light.parms[7] = 1.0f;
    const std::vector<LightStageColor> pulsed = EvaluateLightStages(pulse, light, nullptr, 2.0f);
    passed = passed && pulse.stages.size() == 2 && pulse.stages[1].transformed && pulsed.size() == 1 && pulsed[0].image == "lights/b.tga" &&
             Near(pulsed[0].color[1], 0.5f, 1e-6f) && (ExpressionReads(pulse.stages[0].color[0]) & kExpressionReadsTime) != 0;

    passed = passed && materials["fogs/thick"].fogLight && !materials["fogs/thick"].castsShadow;
    passed = passed && materials["textures/glass"].translucent && !materials["textures/glass"].castsShadow && !materials["textures/glass"].lit;
    passed = passed && materials["textures/wall"].lit && materials["textures/wall"].castsShadow && !materials["textures/wall"].translucent;
    passed = passed && materials["textures/grate"].lit && materials["textures/grate"].alphaTest && materials["textures/grate"].castsShadow;
    passed = passed && materials["textures/shadowed"].translucent && materials["textures/shadowed"].castsShadow;
    passed = passed && !materials["textures/sky"].castsShadow && !materials["textures/sky"].translucent;
    passed = passed && materials["textures/filter"].translucent && !materials["textures/opaque"].translucent;
    // An expression must not take the token after it: the stage still closes.
    passed = passed && materials["textures/next"].stages.size() == 1 && !materials["textures/next"].stages[0].color[3].Empty();
    return Check(passed, "light materials and coverage scan as id reads them");
}

// ------------------------------------------------------------------------------------------------
// Map entities and lights
// ------------------------------------------------------------------------------------------------

static const MapEntity * Named(const std::vector<MapEntity> & entities, const char * name)
{
    for (const MapEntity & entity : entities)
    {
        if (entity.String("name") == name)
        {
            return &entity;
        }
    }

    return nullptr;
}

static bool Entities()
{
    static constexpr const char * kMap = R"(Version 2
// worldspawn with a brush
{
"classname" "worldspawn"
{ brushDef3 { ( 0 0 1 -64 ) ( ( 0.03 0 0 ) ( 0 0.03 0 ) ) "textures/a" 0 0 0 } }
}
{
"Classname" "light"
"name" "point"
"origin" "10 20 30"
"light_radius" "100 50 25"
"_color" "1 0.5 0.25"
"texture" "lights/round"
}
{
"classname" "light"
"name" "bad"
"light_target" "0 0 -100"
}
{
"classname" "light"
"name" "spot"
"origin" "0 0 100"
"light_target" "0 0 -100"
"light_up" "0 50 0"
"light_right" "50 0 0"
"rotation" "1 0 0 0 1 0 0 0 1"
}
)";
    std::vector<MapEntity> entities;
    std::string error;
    bool passed = ParseMapEntities(kMap, entities, error) && entities.size() == 4 && entities[0].primitives == 1 &&
                  entities[1].String("classname") == "light";
    passed = passed && !ParseMapEntities("{ \"a\" }", entities, error) && !ParseMapEntities("{ \"a\" \"b\"", entities, error) &&
             !ParseMapEntities("\"a\" \"b\"", entities, error);
    (void)ParseMapEntities(kMap, entities, error);

    // Point light: id's defaults and box projection.
    RenderLight point;
    LightVolume volume;
    passed = passed && ParseRenderLight(*Named(entities, "point"), point, error) && point.pointLight && point.shader == "lights/round" &&
             point.parms[1] == 0.5f && point.parms[3] == 1.0f && DeriveLightVolume(point, volume, error) &&
             Near(volume.boundsMin[0], -90.0f, 1e-3f) && Near(volume.boundsMax[2], 55.0f, 1e-3f);

    const auto Plane = [](const std::array<float, 4> & plane, const Vec3 & p)
    {
        return plane[0] * p[0] + plane[1] * p[1] + plane[2] * p[2] + plane[3];
    };

    // At the origin the projection reads its centre; 50 units along +x reaches s = 0.75.
    passed = passed && Near(Plane(volume.project[0], { 10.0f, 20.0f, 30.0f }), 0.5f, 1e-5f) &&
             Near(Plane(volume.project[0], { 60.0f, 20.0f, 30.0f }), 0.75f, 1e-5f) && Near(Plane(volume.project[2], { 1.0f, 2.0f, 3.0f }), 1.0f, 1e-6f) &&
             Near(Plane(volume.project[3], { 10.0f, 20.0f, 55.0f }), 1.0f, 1e-5f);

    // Target without up and right: id refuses it.
    RenderLight bad;
    passed = passed && !ParseRenderLight(*Named(entities, "bad"), bad, error);

    // Spot light: the target projects to the image centre, Q grows along it.
    RenderLight spot;
    LightVolume cone;
    passed = passed && ParseRenderLight(*Named(entities, "spot"), spot, error) && !spot.pointLight && DeriveLightVolume(spot, cone, error);
    const Vec3 target = { 0.0f, 0.0f, 0.0f };
    const float q = Plane(cone.project[2], target);
    passed = passed && q > 0.0f && Near(Plane(cone.project[0], target) / q, 0.5f, 1e-4f) && Near(Plane(cone.project[1], target) / q, 0.5f, 1e-4f) &&
             cone.boundsMax[2] > 91.0f && cone.boundsMax[2] < 100.0f && cone.boundsMin[2] <= 0.5f;
    return Check(passed, "map entities and render lights derive as id's");
}

static bool Classes()
{
    std::map<std::string, MaterialInfo> materials;
    std::string error;
    (void)ScanMaterials(R"(
lights/steady { { map a.tga colored zeroClamp } }
lights/flicker { { map a.tga red sintable[ time ] green 1 blue 1 } }
lights/hum { { map a.tga rgb sound } }
lights/spin { { map a.tga rotate time } }
fogs/f { fogLight { map _fog } }
)",
                        materials, error);

    const auto Classify = [&](const char * keys, const char * script = "")
    {
        std::vector<MapEntity> entities;
        std::string text = std::string("{ \"classname\" \"light\" \"name\" \"l\" ") + keys + " }\n{ \"classname\" \"trigger\" \"target\" \"switched\" }";
        (void)ParseMapEntities(text, entities, error);
        RenderLight light;
        (void)ParseRenderLight(entities[0], light, error);
        const auto found = materials.find(light.shader);
        std::string reason;
        return ClassifyLight(entities[0], light, found != materials.end() ? &found->second : nullptr, MakeLightContext(entities, script), reason);
    };

    bool passed = Classify("\"texture\" \"lights/steady\"") == LightClass::Static && Classify("\"texture\" \"lights/flicker\"") == LightClass::Animated &&
                  Classify("\"texture\" \"lights/hum\"") == LightClass::Sound && Classify("\"texture\" \"lights/spin\"") == LightClass::Moving &&
                  Classify("\"texture\" \"fogs/f\"") == LightClass::Fog && Classify("\"texture\" \"lights/steady\" \"start_off\" \"1\"") == LightClass::Switched &&
                  Classify("\"texture\" \"lights/steady\" \"bind\" \"mover\"") == LightClass::Moving &&
                  Classify("\"texture\" \"lights/missing\"") == LightClass::Moving &&
                  Classify("\"texture\" \"lights/steady\"", "$l.Off();") == LightClass::Switched &&
                  Classify("\"texture\" \"lights/steady\"", "$l.setShader( \"x\" );") == LightClass::Moving &&
                  Classify("\"texture\" \"lights/steady\"", "$l2.Off();") == LightClass::Static;

    // A light some entity targets switches.
    std::vector<MapEntity> entities;
    (void)ParseMapEntities("{ \"classname\" \"light\" \"name\" \"switched\" \"texture\" \"lights/steady\" }\n{ \"target\" \"switched\" }", entities,
                           error);
    RenderLight light;
    std::string reason;
    passed = passed && ParseRenderLight(entities[0], light, error) &&
             ClassifyLight(entities[0], light, &materials["lights/steady"], MakeLightContext(entities, ""), reason) == LightClass::Switched;
    return Check(passed, "lights fall into classes A to F by id's keys, materials and scripts");
}

// A light image of one value, 'size' square.
static LightImage Flat(int size, float value)
{
    LightImage image;
    image.width = size;
    image.height = size;
    image.rgb.assign(static_cast<std::size_t>(size * size * 3), value);
    return image;
}

static LightSource PointSource(const Vec3 & origin, float radius, const Vec3 & color, const LightImage * projection, const LightImage * falloff)
{
    RenderLight light;
    light.pointLight = true;
    light.origin = origin;
    light.lightRadius = { radius, radius, radius };
    LightSource source;
    std::string error;
    (void)DeriveLightVolume(light, source.volume, error);
    source.falloff = falloff;
    LightStageColor stage;
    stage.image = "flat";
    stage.zeroClamp = true;
    stage.color = color;
    source.stages.push_back(stage);
    source.images.push_back(projection);
    return source;
}

static bool Evaluation()
{
    // Bilinear sampling with GL's texel centres; zero clamp fades to black past the edge.
    LightImage ramp;
    ramp.width = 2;
    ramp.height = 1;
    ramp.rgb = { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f };
    bool passed = Near(ramp.Sample(0.5f, 0.5f, false)[0], 0.5f, 1e-6f) && Near(ramp.Sample(0.25f, 0.5f, false)[0], 0.0f, 1e-6f) &&
                  Near(ramp.Sample(1.0f, 0.5f, false)[0], 1.0f, 1e-6f) && Near(ramp.Sample(1.0f, 0.5f, true)[0], 0.5f, 1e-6f);

    const LightImage white = Flat(4, 1.0f);
    const LightSource light = PointSource({ 0.0f, 0.0f, 100.0f }, 200.0f, { 1.0f, 0.5f, 0.25f }, &white, &white);

    // Straight below, facing it: colour x 1; at 60 degrees, half.
    const Vec3 below = EvaluateLight(light, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f });
    const Vec3 slanted = EvaluateLight(light, { 0.0f, 0.0f, 0.0f }, { 0.0f, std::sqrt(0.75f), 0.5f });
    const Vec3 behind = EvaluateLight(light, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f });
    passed = passed && Near(below[0], 1.0f, 1e-5f) && Near(below[2], 0.25f, 1e-5f) && Near(slanted[0], 0.5f, 1e-4f) && behind[0] == 0.0f;
    return Check(passed, "a light's value is colour x projection x falloff x N.L");
}

// ------------------------------------------------------------------------------------------------
// Baking
// ------------------------------------------------------------------------------------------------

static void AddQuad(ProcSurface & surface, const Vec3 & a, const Vec3 & b, const Vec3 & c, const Vec3 & d, const Vec3 & normal)
{
    const std::uint32_t first = static_cast<std::uint32_t>(surface.vertices.size());

    for (const Vec3 & corner : { a, b, c, d })
    {
        ProcVertex vertex;
        vertex.position = corner;
        vertex.normal = normal;
        vertex.uv = { corner[0] / 64.0f, corner[1] / 64.0f };
        surface.vertices.push_back(vertex);
    }

    for (const std::uint32_t index : { 0U, 1U, 2U, 0U, 2U, 3U })
    {
        surface.indices.push_back(first + index);
    }
}

static bool Bake()
{
    // A 512 x 512 floor at z 0, a 32-unit roof tile at z 64 over (64..96, 64..96), whose shadow
    // from the light falls on (128..192, 128..192), a grate and an unlit panel; one white point
    // light at (0, 0, 128) reaching 512 units.
    ProcFile proc;
    proc.areaCount = 1;
    ProcModel model;
    model.name = "_area0";
    ProcSurface floor;
    floor.material = "floor";
    AddQuad(floor, { -256.0f, -256.0f, 0.0f }, { 256.0f, -256.0f, 0.0f }, { 256.0f, 256.0f, 0.0f }, { -256.0f, 256.0f, 0.0f }, { 0.0f, 0.0f, 1.0f });
    ProcSurface roof;
    roof.material = "roof";
    AddQuad(roof, { 64.0f, 64.0f, 64.0f }, { 96.0f, 64.0f, 64.0f }, { 96.0f, 96.0f, 64.0f }, { 64.0f, 96.0f, 64.0f }, { 0.0f, 0.0f, -1.0f });
    ProcSurface grate;
    grate.material = "grate";
    AddQuad(grate, { -64.0f, -64.0f, 8.0f }, { -32.0f, -64.0f, 8.0f }, { -32.0f, -32.0f, 8.0f }, { -64.0f, -32.0f, 8.0f }, { 0.0f, 0.0f, 1.0f });
    ProcSurface panel;
    panel.material = "panel";
    AddQuad(panel, { 200.0f, -200.0f, 16.0f }, { 216.0f, -200.0f, 16.0f }, { 216.0f, -184.0f, 16.0f }, { 200.0f, -184.0f, 16.0f },
            { 0.0f, 0.0f, 1.0f });
    model.surfaces = { floor, roof, grate, panel };
    proc.models.push_back(model);

    const LightImage white = Flat(4, 1.0f);
    LightmapScene scene;
    scene.proc = &proc;
    scene.materials["floor"] = { true, true, false };
    scene.materials["roof"] = { true, true, false };
    scene.materials["grate"] = { true, false, true };
    scene.materials["panel"] = { false, false, false };
    scene.lights.push_back(PointSource({ 0.0f, 0.0f, 128.0f }, 512.0f, { 0.5f, 0.75f, 1.0f }, &white, &white));

    LightmapPolicy policy;
    WorldLighting lighting;
    std::vector<LightmapPage> pages;
    LightmapStats stats;
    std::string error;
    bool passed = BakeLightmaps(scene, policy, lighting, pages, stats, error) && lighting.areas.size() == 1 && lighting.areas[0].size() == 4 &&
                  pages.size() == 1 && lighting.pages == 1 && stats.litSurfaces == 3 && stats.vertexLitSurfaces == 1 && stats.rays > 0;

    if (!passed)
    {
        std::fprintf(stderr, "bake: %s\n", error.c_str());
        return Check(false, "lightmaps bake intensity, chroma, shadows and pages");
    }

    // The floor: every triangle on page 0, UVs inside it, chroma the light's (blue strongest).
    const WorldLitSurface & lit = lighting.areas[0][0];
    passed = lit.pages.size() == 2 && lit.pages[0] == 0 && lit.pages[1] == 0;

    for (const WorldLitVertex & vertex : lit.vertices)
    {
        passed = passed && vertex.lightmapUv[0] > 0.0f && vertex.lightmapUv[0] < 1.0f && vertex.lightmapUv[1] > 0.0f && vertex.lightmapUv[1] < 1.0f &&
                 Near(vertex.color[1] / vertex.color[2], 0.75f, 0.02f) && Near(vertex.color[0] / vertex.color[2], 0.5f, 0.02f);
    }

    // The light at a floor point through the page: vertex colour (chroma x exposure) at the
    // nearest corner times the texel, against the analytic value. The quad's UVs map linearly,
    // so a point's UV interpolates them.
    const auto Texel = [&](float x, float y)
    {
        const float u = (x + 256.0f) / 512.0f;
        const float v = (y + 256.0f) / 512.0f;
        const auto & a = lit.vertices[0].lightmapUv;
        const auto & c = lit.vertices[2].lightmapUv;
        const float pageX = (a[0] + (c[0] - a[0]) * u) * static_cast<float>(pages[0].size);
        const float pageY = (a[1] + (c[1] - a[1]) * v) * static_cast<float>(pages[0].size);
        const int tx = static_cast<int>(pageX);
        const int ty = static_cast<int>(pageY);
        return static_cast<float>(pages[0].texels[static_cast<std::size_t>(ty * pages[0].size + tx)]) / 128.0f;
    };

    // Directly below the light: N.L 1, white images: intensity 1 x blue's 1.0 (chroma 1).
    const float exposure = lit.vertices[0].color[2];
    passed = passed && Near(Texel(0.0f, 0.0f) * exposure, 1.0f, 0.03f);

    // At (128, 0): N.L = 128 / |(128, 0, 128)|.
    passed = passed && Near(Texel(128.0f, 0.0f) * exposure, 128.0f / std::sqrt(2.0f * 128.0f * 128.0f), 0.04f);

    // In the roof tile's shadow the floor is dark; beside it, lit.
    passed = passed && Texel(160.0f, 160.0f) * exposure < 0.05f && Texel(160.0f, 100.0f) * exposure > 0.3f;

    // The grate: lit per vertex, no page; the unlit panel: full colour, no page.
    const WorldLitSurface & grated = lighting.areas[0][2];
    const WorldLitSurface & unlit = lighting.areas[0][3];
    passed = passed && grated.pages[0] == kBatchNoLightmap && grated.vertices[0].color[2] > 0.5f && grated.vertices[0].color[2] <= 255.0f / 128.0f &&
             unlit.pages[0] == kBatchNoLightmap && unlit.vertices[0].color[0] == 1.0f;

    // The roof faces away from the light above it: black.
    passed = passed && Texel(0.0f, 0.0f) > 0.0f && lighting.areas[0][1].pages[0] == 0;
    return Check(passed, "lightmaps bake intensity, chroma, shadows and pages");
}

// A grate's pattern: a 16x16 mask of 4-texel stripes (alpha test 0.5) on a quad halfway between a light
// and a floor casts stripes twice as wide on the floor, dark under its bars and lit under its gaps; its
// mask's levels average what it lets through; a mask the scene lacks is refused.
static bool GrateShadow()
{
    std::vector<std::uint8_t> alpha(16 * 16);

    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; ++x)
        {
            alpha[static_cast<std::size_t>(y * 16 + x)] = (x / 4) % 2 == 0 ? 255 : 0;
        }
    }

    ShadowMask mask;
    bool passed = BuildShadowMask(16, 16, alpha, 0.5f, mask) && mask.levels.size() == 5 && mask.levels[0].transmit[0] == 0 &&
                  mask.levels[0].transmit[4] == 255 && mask.levels[1].transmit[0] == 0 && mask.levels[1].transmit[2] == 255 &&
                  mask.levels[3].transmit[0] == 128 && mask.levels[4].transmit[0] == 128 && !BuildShadowMask(0, 0, {}, 0.5f, mask);
    passed = Check(passed, "a grate's mask takes the alpha test and averages it down its levels") && passed;
    BuildShadowMask(16, 16, alpha, 0.5f, mask);

    // The floor at z 0, the grate at z 128 over (-64..64, -64..64), UVs a repeat every 64 units (AddQuad):
    // its stripe k covers x -64 + 16k to -48 + 16k, a bar for even k; the light at (0, 0, 256) doubles
    // them on the floor (stripe 2's bar over x -64..-32, stripe 3's gap over -32..0).
    ProcFile proc;
    proc.areaCount = 1;
    ProcModel model;
    model.name = "_area0";
    ProcSurface floor;
    floor.material = "floor";
    AddQuad(floor, { -256.0f, -256.0f, 0.0f }, { 256.0f, -256.0f, 0.0f }, { 256.0f, 256.0f, 0.0f }, { -256.0f, 256.0f, 0.0f }, { 0.0f, 0.0f, 1.0f });
    ProcSurface grate;
    grate.material = "grate";
    AddQuad(grate, { -64.0f, -64.0f, 128.0f }, { 64.0f, -64.0f, 128.0f }, { 64.0f, 64.0f, 128.0f }, { -64.0f, 64.0f, 128.0f }, { 0.0f, 0.0f, -1.0f });
    model.surfaces = { floor, grate };
    proc.models.push_back(model);

    const LightImage white = Flat(4, 1.0f);
    LightmapScene scene;
    scene.proc = &proc;
    scene.materials["floor"] = { true, true, false };
    // As id's grates: noShadows, so only its mask casts.
    scene.materials["grate"] = { true, false, true, 0 };
    scene.masks.push_back(mask);
    scene.lights.push_back(PointSource({ 0.0f, 0.0f, 256.0f }, 1024.0f, { 1.0f, 1.0f, 1.0f }, &white, &white));

    LightmapPolicy policy;
    policy.chromaEdge = 0.0f;
    policy.probeSpacing = 0.0f;
    WorldLighting lighting;
    std::vector<LightmapPage> pages;
    LightmapStats stats;
    std::string error;
    passed = BakeLightmaps(scene, policy, lighting, pages, stats, error) && stats.maskedOccluders == 2 && stats.maskedHits > 0 && pages.size() == 1;

    if (!passed)
    {
        std::fprintf(stderr, "grate bake: %s\n", error.c_str());
        return Check(false, "a grate casts its pattern");
    }

    // The floor's light at a point, read from whichever bake 'lighting' and 'pages' hold.
    const auto Texel = [&](float x, float y)
    {
        const WorldLitSurface & lit = lighting.areas[0][0];
        const LightmapPage & page = pages[lit.pages[0]];
        const float u = (x + 256.0f) / 512.0f;
        const float v = (y + 256.0f) / 512.0f;
        const auto & a = lit.vertices[0].lightmapUv;
        const auto & c = lit.vertices[2].lightmapUv;
        const int tx = static_cast<int>((a[0] + (c[0] - a[0]) * u) * static_cast<float>(page.size));
        const int ty = static_cast<int>((a[1] + (c[1] - a[1]) * v) * static_cast<float>(page.size));
        return static_cast<float>(page.texels[static_cast<std::size_t>(ty * page.size + tx)]) / 128.0f * lit.vertices[0].color[2];
    };

    // Under bars 2 and 4 dark, under gaps 3 and 5 lit as the floor beside the grate's shadow.
    const float open = Texel(-16.0f, 200.0f);
    passed = open > 0.5f && Texel(-48.0f, 0.0f) < 0.05f * open && Texel(16.0f, 0.0f) < 0.05f * open && Texel(-16.0f, 0.0f) > 0.9f * open &&
             Texel(48.0f, 0.0f) > 0.9f * open;
    passed = Check(passed, "a grate between a light and the floor casts its stripes") && passed;

    // Stripes of 2 texels (16 units on the floor) blur in 16-unit texels; at a pattern luxel of 4 the floor's
    // chart bakes again and resolves them (stripe 8's bar over x 0..16, stripe 9's gap over 16..32).
    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; ++x)
        {
            alpha[static_cast<std::size_t>(y * 16 + x)] = (x / 2) % 2 == 0 ? 255 : 0;
        }
    }

    BuildShadowMask(16, 16, alpha, 0.5f, scene.masks[0]);
    policy.patternLuxel = 4.0f;
    passed = BakeLightmaps(scene, policy, lighting, pages, stats, error) && stats.patternCharts == 1 && stats.patternTexels > 0;

    if (!passed)
    {
        std::fprintf(stderr, "grate refine bake: %s\n", error.c_str());
        return Check(false, "a grate's finer pattern refines the chart it falls on");
    }

    const float refinedOpen = Texel(-16.0f, 200.0f);
    passed = refinedOpen > 0.5f && Texel(8.0f, 0.0f) < 0.05f * refinedOpen && Texel(24.0f, 0.0f) > 0.9f * refinedOpen &&
             Texel(-24.0f, 0.0f) < 0.05f * refinedOpen && Texel(-8.0f, 0.0f) > 0.9f * refinedOpen;
    passed = Check(passed, "a grate's finer pattern refines the chart it falls on") && passed;

    // A material naming a mask the scene lacks.
    scene.masks.clear();
    passed = Check(!BakeLightmaps(scene, policy, lighting, pages, stats, error), "a shadow mask the scene lacks is refused") && passed;
    return passed;
}

// A light whose projected image has a grate painted in (stripes 2 texels wide in 64, 16 units on the floor
// under a 256-unit point light) is patterned: the floor's chart bakes again at the pattern luxel and resolves
// the stripes; the same light with a flat image refines nothing.
static bool PatternedLight()
{
    ProcFile proc;
    proc.areaCount = 1;
    ProcModel model;
    model.name = "_area0";
    ProcSurface floor;
    floor.material = "floor";
    AddQuad(floor, { -256.0f, -256.0f, 0.0f }, { 256.0f, -256.0f, 0.0f }, { 256.0f, 256.0f, 0.0f }, { -256.0f, 256.0f, 0.0f }, { 0.0f, 0.0f, 1.0f });
    model.surfaces = { floor };
    proc.models.push_back(model);

    LightImage stripes = Flat(64, 1.0f);

    for (int y = 0; y < 64; ++y)
    {
        for (int x = 0; x < 64; ++x)
        {
            const float value = (x / 2) % 2 == 0 ? 0.0f : 1.0f;

            for (std::size_t channel = 0; channel < 3; ++channel)
            {
                stripes.rgb[(static_cast<std::size_t>(y) * 64U + static_cast<std::size_t>(x)) * 3U + channel] = value;
            }
        }
    }

    const LightImage white = Flat(64, 1.0f);
    LightmapScene scene;
    scene.proc = &proc;
    scene.materials["floor"] = { true, true, false };
    scene.lights.push_back(PointSource({ 0.0f, 0.0f, 128.0f }, 256.0f, { 1.0f, 1.0f, 1.0f }, &stripes, &white));

    LightmapPolicy policy;
    policy.chromaEdge = 0.0f;
    policy.probeSpacing = 0.0f;
    policy.patternLuxel = 4.0f;
    WorldLighting lighting;
    std::vector<LightmapPage> pages;
    LightmapStats stats;
    std::string error;
    bool passed = BakeLightmaps(scene, policy, lighting, pages, stats, error) && stats.patternedLights == 1 && stats.patternCharts == 1;

    if (!passed)
    {
        std::fprintf(stderr, "patterned light bake: %s\n", error.c_str());
        return Check(false, "a patterned light refines the chart it reaches");
    }

    const auto Texel = [&](float x, float y)
    {
        const WorldLitSurface & lit = lighting.areas[0][0];
        const LightmapPage & page = pages[lit.pages[0]];
        const auto & a = lit.vertices[0].lightmapUv;
        const auto & c = lit.vertices[2].lightmapUv;
        const int tx = static_cast<int>((a[0] + (c[0] - a[0]) * (x + 256.0f) / 512.0f) * static_cast<float>(page.size));
        const int ty = static_cast<int>((a[1] + (c[1] - a[1]) * (y + 256.0f) / 512.0f) * static_cast<float>(page.size));
        return static_cast<float>(page.texels[static_cast<std::size_t>(ty * page.size + tx)]) / 128.0f * lit.vertices[0].color[2];
    };

    // Across the stripes (along x or y, whichever the projection maps them to) the light swings from dark to
    // full; at 16-unit texels it would hold near half.
    float swing = 0.0f;

    for (const bool alongX : { true, false })
    {
        float low = 1e9f;
        float high = 0.0f;

        for (float at = -60.0f; at <= 60.0f; at += 2.0f)
        {
            const float value = alongX ? Texel(at, 4.0f) : Texel(4.0f, at);
            low = std::min(low, value);
            high = std::max(high, value);
        }

        swing = std::max(swing, high > 0.0f ? (high - low) / high : 0.0f);
    }

    passed = Check(swing > 0.8f, "a patterned light refines the chart it reaches") && passed;

    // A flat image: no pattern, nothing refined.
    scene.lights[0].images[0] = &white;
    passed = Check(BakeLightmaps(scene, policy, lighting, pages, stats, error) && stats.patternedLights == 0 && stats.patternCharts == 0,
                   "a smooth light refines nothing") && passed;
    return passed;
}

// Ambient probes over Bake()'s floor: one level of probes 64 units above it, each taking the light as
// a surface facing it would, times the facing share; a wall between the light and the floor's far
// strip leaves its probes dark; a layer's light over one corner adds a share to the probes it reaches
// alone; under the open sky only every fourth column stands; no spacing, no probes.
static bool Probes()
{
    ProcFile proc;
    proc.areaCount = 1;
    ProcModel model;
    model.name = "_area0";
    ProcSurface floor;
    floor.material = "floor";
    AddQuad(floor, { -256.0f, -256.0f, 0.0f }, { 256.0f, -256.0f, 0.0f }, { 256.0f, 256.0f, 0.0f }, { -256.0f, 256.0f, 0.0f }, { 0.0f, 0.0f, 1.0f });
    ProcSurface roof;
    roof.material = "roof";
    AddQuad(roof, { 64.0f, 64.0f, 64.0f }, { 96.0f, 64.0f, 64.0f }, { 96.0f, 96.0f, 64.0f }, { 64.0f, 96.0f, 64.0f }, { 0.0f, 0.0f, -1.0f });
    model.surfaces = { floor, roof };
    proc.models.push_back(model);

    const LightImage white = Flat(4, 1.0f);
    LightmapScene scene;
    scene.proc = &proc;
    scene.materials["floor"] = { true, true, false };
    scene.materials["roof"] = { true, true, false };
    scene.lights.push_back(PointSource({ 0.0f, 0.0f, 128.0f }, 512.0f, { 0.5f, 0.75f, 1.0f }, &white, &white));
    LightSource layered = PointSource({ -224.0f, -224.0f, 96.0f }, 96.0f, { 1.0f, 1.0f, 1.0f }, &white, &white);
    layered.name = "corner";
    layered.layer = 0;
    scene.lights.push_back(layered);
    LightmapLayer layer;
    layer.lights = { "corner" };
    layer.colors = { { 1.0f, 1.0f, 1.0f } };
    scene.layers.push_back(layer);

    // A wall at x 160, between the light and the probes beyond it.
    scene.occluders.push_back({ { Vec3{ 160.0f, -400.0f, -10.0f }, Vec3{ 160.0f, 400.0f, -10.0f }, Vec3{ 160.0f, 400.0f, 400.0f } } });
    scene.occluders.push_back({ { Vec3{ 160.0f, -400.0f, -10.0f }, Vec3{ 160.0f, 400.0f, 400.0f }, Vec3{ 160.0f, -400.0f, 400.0f } } });

    // A ceiling at z 300 over y below 160 (rows 0 to 6); rows 7 and 8 lie under the open sky.
    scene.occluders.push_back({ { Vec3{ -400.0f, -400.0f, 300.0f }, Vec3{ 400.0f, -400.0f, 300.0f }, Vec3{ 400.0f, 160.0f, 300.0f } } });
    scene.occluders.push_back({ { Vec3{ -400.0f, -400.0f, 300.0f }, Vec3{ 400.0f, 160.0f, 300.0f }, Vec3{ -400.0f, 160.0f, 300.0f } } });

    LightmapPolicy policy;
    WorldLighting lighting;
    std::vector<LightmapPage> pages;
    LightmapStats stats;
    std::string error;
    bool passed = BakeLightmaps(scene, policy, lighting, pages, stats, error) && lighting.probes.size() == 1;

    if (!passed)
    {
        std::fprintf(stderr, "probes: %s\n", error.c_str());
        return Check(false, "probes bake the light a body receives above the floors");
    }

    const WorldProbeGrid & grid = lighting.probes[0];
    const auto Find = [&grid](std::uint16_t x, std::uint16_t y, std::uint16_t z) -> const WorldProbe *
    {
        for (const WorldProbe & probe : grid.probes)
        {
            if (probe.cell == std::array<std::uint16_t, 3>{ x, y, z })
            {
                return &probe;
            }
        }

        return nullptr;
    };

    // The grid starts at the area's corner: cells 0..8 across, one level at z 64 (cell 1); under the
    // ceiling every column (rows 0 to 6), under the open sky only every fourth across (row 8's 0, 4, 8).
    passed = grid.origin == std::array<float, 3>{ -256.0f, -256.0f, 0.0f } && grid.spacing == 64.0f && grid.probes.size() == 66 &&
             stats.probes == 66 && stats.probeOutdoor == 3 && stats.probeOutdoorSkipped == 15 && stats.probeEmptyAreas == 0 &&
             Find(4, 8, 1) != nullptr && Find(5, 8, 1) == nullptr && Find(4, 7, 1) == nullptr;

    for (std::size_t index = 0; passed && index < grid.probes.size(); ++index)
    {
        passed = grid.probes[index].cell[2] == 1 && (index == 0 || ProbeCellKey(grid.probes[index - 1].cell) < ProbeCellKey(grid.probes[index].cell));
    }

    // Under the light, 64 units below it: the light's colour, as a surface facing it takes it, times
    // the facing share 0.5: (0.25, 0.375, 0.5) as bytes.
    const WorldProbe * centre = Find(4, 4, 1);
    passed = passed && centre != nullptr && centre->color == std::array<std::uint8_t, 3>{ 32, 48, 64 } && centre->layers.empty();

    // Beyond the wall (x 192): dark. Before it (x 128): lit.
    const WorldProbe * shadowed = Find(7, 4, 1);
    const WorldProbe * lit = Find(6, 4, 1);
    passed = passed && shadowed != nullptr && shadowed->color == std::array<std::uint8_t, 3>{ 0, 0, 0 } && lit != nullptr && lit->color[2] > 20;

    // The corner's layer light reaches the corner probe alone; it adds a share, the static light stays.
    const WorldProbe * corner = Find(0, 0, 1);
    passed = passed && corner != nullptr && corner->layers.size() == 1 && corner->layers[0].layer == 0 && corner->layers[0].color[0] > 0 &&
             stats.probeShares >= 1 && Find(4, 0, 1) != nullptr && Find(4, 0, 1)->layers.empty();

    // No spacing: no probes.
    policy.probeSpacing = 0.0f;
    passed = passed && BakeLightmaps(scene, policy, lighting, pages, stats, error) && lighting.probes.empty() && stats.probes == 0;
    return Check(passed, "probes bake the light a body receives above the floors");
}

// The floor and grate of Bake() under the static light, with a switched layer's light over the
// floor's far corner: the static bake stays as it was, the layer gets its own page and charts, the
// floor's triangles there sample the layer's light, the grate takes it per vertex, and the panel
// outside its reach has no layer.
static bool LayerBake()
{
    ProcFile proc;
    proc.areaCount = 1;
    ProcModel model;
    model.name = "_area0";
    ProcSurface floor;
    floor.material = "floor";
    AddQuad(floor, { -256.0f, -256.0f, 0.0f }, { 256.0f, -256.0f, 0.0f }, { 256.0f, 256.0f, 0.0f }, { -256.0f, 256.0f, 0.0f }, { 0.0f, 0.0f, 1.0f });
    ProcSurface grate;
    grate.material = "grate";
    AddQuad(grate, { 180.0f, 180.0f, 8.0f }, { 212.0f, 180.0f, 8.0f }, { 212.0f, 212.0f, 8.0f }, { 180.0f, 212.0f, 8.0f }, { 0.0f, 0.0f, 1.0f });
    ProcSurface panel;
    panel.material = "floor";
    AddQuad(panel, { -216.0f, -216.0f, 16.0f }, { -200.0f, -216.0f, 16.0f }, { -200.0f, -200.0f, 16.0f }, { -216.0f, -200.0f, 16.0f },
            { 0.0f, 0.0f, 1.0f });
    model.surfaces = { floor, grate, panel };
    proc.models.push_back(model);

    const LightImage white = Flat(4, 1.0f);
    LightmapScene scene;
    scene.proc = &proc;
    scene.materials["floor"] = { true, true, false };
    scene.materials["grate"] = { true, false, true };
    scene.lights.push_back(PointSource({ 0.0f, 0.0f, 128.0f }, 512.0f, { 0.5f, 0.75f, 1.0f }, &white, &white));

    LightmapPolicy policy;
    WorldLighting plain;
    std::vector<LightmapPage> plainPages;
    LightmapStats plainStats;
    std::string error;
    bool passed = BakeLightmaps(scene, policy, plain, plainPages, plainStats, error);

    LightSource layerLight = PointSource({ 200.0f, 200.0f, 64.0f }, 100.0f, { 1.0f, 0.5f, 0.25f }, &white, &white);
    layerLight.castsShadows = false;
    layerLight.layer = 0;
    scene.lights.push_back(layerLight);
    LightmapLayer layer;
    layer.lights = { "switched" };
    layer.colors = { { 1.0f, 0.5f, 0.25f } };
    scene.layers.push_back(layer);
    WorldLighting lighting;
    std::vector<LightmapPage> pages;
    LightmapStats stats;
    passed = passed && BakeLightmaps(scene, policy, lighting, pages, stats, error);

    if (!passed)
    {
        std::fprintf(stderr, "layer bake: %s\n", error.c_str());
        return Check(false, "a layer bakes apart from the static light");
    }

    // The static light's pages and surfaces are as without the layer; the layer adds a page.
    passed = plainPages.size() == 1 && pages.size() == 2 && lighting.pages == 2 && pages[0].texels == plainPages[0].texels &&
             stats.layerPages == 1 && stats.layerCharts > 0 && stats.layers.size() == 1 && stats.layers[0].surfaces == 2 &&
             lighting.layers.size() == 1 && lighting.layers[0].lights == layer.lights && lighting.layers[0].lightClass == 2;

    for (std::size_t surface = 0; passed && surface < 3; ++surface)
    {
        const WorldLitSurface & before = plain.areas[0][surface];
        const WorldLitSurface & after = lighting.areas[0][surface];
        passed = before.pages == after.pages && before.indices == after.indices && before.vertices.size() == after.vertices.size();
    }

    // The floor: its layer on page 1. Through the layer's UVs, the texel under the light times the
    // vertex colour is its value there: N.L 1 at 64 units, white images, the colour's red 1.0.
    const WorldLitSurface & lit = lighting.areas[0][0];
    passed = passed && lit.layers.size() == 1 && lit.layers[0].layer == 0 && lit.layers[0].pages.size() == lit.pages.size();

    if (passed)
    {
        const WorldLitLayer & light = lit.layers[0];
        bool sampled = false;

        for (std::size_t triangle = 0; triangle < light.pages.size(); ++triangle)
        {
            if (light.pages[triangle] == kLayerUntouched)
            {
                continue;
            }

            passed = passed && light.pages[triangle] == 1;
            const auto & a = light.lightmapUv[lit.indices[0]];
            const auto & c = light.lightmapUv[lit.indices[2]];
            const float u = (200.0f + 256.0f) / 512.0f;
            const float pageX = (a[0] + (c[0] - a[0]) * u) * static_cast<float>(pages[1].size);
            const float pageY = (a[1] + (c[1] - a[1]) * u) * static_cast<float>(pages[1].size);
            const float texel = static_cast<float>(pages[1].texels[static_cast<std::size_t>(static_cast<int>(pageY) * pages[1].size + static_cast<int>(pageX))]) /
                                128.0f;
            passed = passed && Near(texel * light.color[lit.indices[0]][0], 1.0f, 0.06f);
            sampled = true;
        }

        passed = passed && sampled;
    }

    // The grate: per vertex, no page; the panel far from the layer's light: no layer.
    const WorldLitSurface & grated = lighting.areas[0][1];
    passed = passed && grated.layers.size() == 1 && grated.layers[0].pages[0] == kBatchNoLightmap && grated.layers[0].color[0][0] > 0.5f &&
             lighting.areas[0][2].layers.empty();

    // A light naming a layer the scene lacks is refused.
    scene.lights.back().layer = 1;
    passed = passed && !BakeLightmaps(scene, policy, lighting, pages, stats, error);
    return Check(passed, "a layer bakes apart from the static light");
}

// A floor between a red and a blue light, an unlit wall sharing one of its edges. Chroma subdivision
// splits the floor where the colour turns (and the wall alike along their edge), never under one
// white light, and the rebuilt light misses its colour on fewer texels.
static bool ChromaSubdivision()
{
    ProcFile proc;
    proc.areaCount = 1;
    ProcModel model;
    model.name = "_area0";
    ProcSurface floor;
    floor.material = "floor";
    AddQuad(floor, { -256.0f, -256.0f, 0.0f }, { 256.0f, -256.0f, 0.0f }, { 256.0f, 256.0f, 0.0f }, { -256.0f, 256.0f, 0.0f }, { 0.0f, 0.0f, 1.0f });
    ProcSurface wall;
    wall.material = "panel";
    AddQuad(wall, { 256.0f, -256.0f, 0.0f }, { -256.0f, -256.0f, 0.0f }, { -256.0f, -256.0f, 128.0f }, { 256.0f, -256.0f, 128.0f },
            { 0.0f, 1.0f, 0.0f });
    model.surfaces = { floor, wall };
    proc.models.push_back(model);

    const LightImage white = Flat(4, 1.0f);
    LightmapScene scene;
    scene.proc = &proc;
    scene.materials["floor"] = { true, false, false };
    scene.materials["panel"] = { false, false, false };
    scene.lights.push_back(PointSource({ -200.0f, 0.0f, 64.0f }, 400.0f, { 1.0f, 0.1f, 0.1f }, &white, &white));
    scene.lights.push_back(PointSource({ 200.0f, 0.0f, 64.0f }, 400.0f, { 0.1f, 0.1f, 1.0f }, &white, &white));

    LightmapPolicy policy;
    WorldLighting plain;
    WorldLighting split;
    std::vector<LightmapPage> pages;
    LightmapStats before;
    LightmapStats after;
    std::string error;
    bool passed = BakeLightmaps(scene, policy, plain, pages, before, error);
    policy.chromaEdge = 64.0f;
    policy.chromaError = 0.1f;
    passed = passed && BakeLightmaps(scene, policy, split, pages, after, error);

    if (!passed)
    {
        std::fprintf(stderr, "chroma: %s\n", error.c_str());
        return Check(false, "chroma subdivision follows the light's colour without T-junctions");
    }

    const WorldLitSurface & lit = split.areas[0][0];
    const WorldLitSurface & panel = split.areas[0][1];
    passed = before.chromaTriangles == 0 && after.chromaSplit > 0 && after.chromaTriangles > 0 && lit.indices.size() / 3 > 2 &&
             panel.indices.size() / 3 > 2 && lit.pages.size() * 3 == lit.indices.size() && after.offColorTexels < before.offColorTexels;

    // Every triangle keeps the floor's winding, and the pieces cover the floor and the wall exactly.
    const auto Corner = [](const WorldLitSurface & surface, std::size_t index) { return surface.vertices[surface.indices[index]].position; };
    float floorArea = 0.0f;
    float wallArea = 0.0f;

    for (std::size_t index = 0; index + 2 < lit.indices.size(); index += 3)
    {
        const Vec3 a = Corner(lit, index);
        const Vec3 b = Corner(lit, index + 1);
        const Vec3 c = Corner(lit, index + 2);
        const float z = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        passed = passed && z > 0.0f;
        floorArea += 0.5f * z;
    }

    for (std::size_t index = 0; index + 2 < panel.indices.size(); index += 3)
    {
        const Vec3 a = Corner(panel, index);
        const Vec3 b = Corner(panel, index + 1);
        const Vec3 c = Corner(panel, index + 2);
        wallArea += 0.5f * std::fabs((b[0] - a[0]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[0] - a[0]));
    }

    passed = passed && Near(floorArea, 512.0f * 512.0f, 1.0f) && Near(wallArea, 512.0f * 128.0f, 1.0f);

    // No corner of either surface lies inside an edge of the other's or its own triangles.
    for (const WorldLitSurface * surface : { &lit, &panel })
    {
        for (std::size_t index = 0; index + 2 < surface->indices.size(); index += 3)
        {
            for (std::size_t edge = 0; edge < 3; ++edge)
            {
                const Vec3 a = Corner(*surface, index + edge);
                const Vec3 b = Corner(*surface, index + (edge + 1) % 3);

                for (const WorldLitSurface * other : { &lit, &panel })
                {
                    for (const WorldLitVertex & vertex : other->vertices)
                    {
                        const Vec3 & p = vertex.position;
                        const Vec3 ab = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
                        const Vec3 ap = { p[0] - a[0], p[1] - a[1], p[2] - a[2] };
                        const float length = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
                        const float t = (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / length;
                        const Vec3 off = { ap[0] - ab[0] * t, ap[1] - ab[1] * t, ap[2] - ab[2] * t };
                        const bool inside = t > 1e-4f && t < 1.0f - 1e-4f && off[0] * off[0] + off[1] * off[1] + off[2] * off[2] < 1e-6f;
                        passed = passed && !inside;
                    }
                }
            }
        }
    }

    // One white light: nothing to follow.
    scene.lights.resize(1);
    scene.lights[0] = PointSource({ 0.0f, 0.0f, 64.0f }, 512.0f, { 1.0f, 1.0f, 1.0f }, &white, &white);
    LightmapStats whiteStats;
    passed = passed && BakeLightmaps(scene, policy, split, pages, whiteStats, error) && whiteStats.chromaTested > 0 && whiteStats.chromaTriangles == 0 &&
             split.areas[0][0].indices.size() == 6;
    return Check(passed, "chroma subdivision follows the light's colour without T-junctions");
}

// ------------------------------------------------------------------------------------------------
// Static models
// ------------------------------------------------------------------------------------------------

static void AddTriangle(ProcSurface & surface, const Vec3 & a, const Vec3 & b, const Vec3 & c)
{
    for (const Vec3 & corner : { a, b, c })
    {
        ProcVertex vertex;
        vertex.position = corner;
        vertex.normal = { 1.0f, 0.0f, 0.0f };
        surface.indices.push_back(static_cast<std::uint32_t>(surface.vertices.size()));
        surface.vertices.push_back(vertex);
    }
}

static MapEntity StaticEntity(const char * name, std::vector<std::pair<std::string, std::string> > keys)
{
    MapEntity entity;
    entity.keys = { { "classname", "func_static" }, { "name", name }, { "model", name } };
    entity.keys.insert(entity.keys.end(), keys.begin(), keys.end());
    return entity;
}

static bool StaticModels()
{
    std::map<std::string, MaterialInfo> materials;
    std::string error;
    // A wall, a flare coloured by the entity, and an opaque panel whose glow stage is coloured too.
    const bool scanned = ScanMaterials("textures/wall { diffusemap textures/wall_d }\n"
                                       "textures/flare { translucent { blend add map textures/flare_d colored } }\n"
                                       "textures/panel { diffusemap textures/panel_d { blend add map textures/panel_add colored } }\n",
                                       materials, error);

    if (!scanned)
    {
        std::fprintf(stderr, "materials: %s\n", error.c_str());
        return Check(false, "static func_static models merge into their areas");
    }

    // Two areas split at x = 0: area 0 on the positive side.
    ProcFile proc;
    proc.areaCount = 2;
    proc.nodes.push_back(ProcNode{ { 1.0f, 0.0f, 0.0f, 0.0f }, { -1, -2 } });
    proc.models.push_back(ProcModel{ "_area0", { ProcSurface{ "textures/wall", {}, {} } } });
    AddTriangle(proc.models.back().surfaces[0], { 10.0f, 0.0f, 0.0f }, { 10.0f, 8.0f, 0.0f }, { 10.0f, 0.0f, 8.0f });
    proc.models.push_back(ProcModel{ "_area1", {} });

    // func_static_1, turned 180 degrees at x = 100: its +150 triangle lands at x = -50 (area 1),
    // its -50 one at x = 150 (area 0).
    ProcModel moved{ "func_static_1", { ProcSurface{ "textures/wall", {}, {} } } };
    AddTriangle(moved.surfaces[0], { 150.0f, 0.0f, 0.0f }, { 150.0f, 8.0f, 0.0f }, { 150.0f, 0.0f, 8.0f });
    AddTriangle(moved.surfaces[0], { -50.0f, 0.0f, 0.0f }, { -50.0f, 8.0f, 0.0f }, { -50.0f, 0.0f, 8.0f });
    proc.models.push_back(moved);

    // A bound copy, a flare, a panel with a flare, and one the script names.
    for (const char * name : { "func_static_2", "func_static_3", "func_static_5" })
    {
        proc.models.push_back(ProcModel{ name, { ProcSurface{ name == std::string("func_static_3") ? "textures/flare" : "textures/wall", {}, {} } } });
        AddTriangle(proc.models.back().surfaces[0], { 0.0f, 0.0f, 0.0f }, { 0.0f, 8.0f, 0.0f }, { 0.0f, 0.0f, 8.0f });
    }

    proc.models.push_back(ProcModel{ "func_static_4", { ProcSurface{ "textures/panel", {}, {} }, ProcSurface{ "textures/flare", {}, {} } } });

    for (ProcSurface & surface : proc.models.back().surfaces)
    {
        AddTriangle(surface, { 0.0f, 0.0f, 0.0f }, { 0.0f, 8.0f, 0.0f }, { 0.0f, 0.0f, 8.0f });
    }

    const std::vector<MapEntity> entities = {
        StaticEntity("func_static_1", { { "origin", "100 0 0" }, { "angle", "180" } }),
        StaticEntity("func_static_2", { { "origin", "50 0 0" }, { "bind", "mover" } }),
        StaticEntity("func_static_3", { { "origin", "50 0 0" }, { "_color", "1 0 0" } }),
        StaticEntity("func_static_4", { { "origin", "50 0 0" }, { "_color", "0 1 0" } }),
        StaticEntity("func_static_5", { { "origin", "50 0 0" } }),
    };
    const LightContext context = MakeLightContext(entities, "void main() { $func_static_5.hide(); }");
    StaticModelStats stats;
    bool passed = MergeStaticModels(proc, entities, context, materials, stats, error);

    std::vector<std::string> names;

    for (const ProcModel & model : proc.models)
    {
        names.push_back(model.name);
    }

    // func_static_1 left whole; the panel's flare stays with func_static_4.
    passed = passed && names == std::vector<std::string>{ "_area0", "_area1", "func_static_2", "func_static_3", "func_static_5", "func_static_4" } &&
             proc.models[5].surfaces.size() == 1 && proc.models[5].surfaces[0].material == "textures/flare";
    passed = passed && stats.inlineModels == 5 && stats.merged == 1 && stats.partial == 1 && stats.keptSurfaces == 2 && stats.parmSurfaces == 1 &&
             stats.triangles == 3 && stats.solidTriangles == 0 && stats.surfacesAdded == 2 && stats.kept.size() == 3 && stats.kept["bound"] == 1 &&
             stats.kept["surfaces"] == 1 && stats.kept["scripted"] == 1;

    // Area 0: its wall gained the turned -50 triangle at x = 150 (y and the normal turned too),
    // and a panel surface; area 1 a new wall surface with the +150 triangle at x = -50.
    const ProcModel & area0 = proc.models[0];
    const ProcModel & area1 = proc.models[1];
    passed = passed && area0.surfaces.size() == 2 && area0.surfaces[0].vertices.size() == 6 && area0.surfaces[0].indices.size() == 6 &&
             area0.surfaces[1].material == "textures/panel" && area1.surfaces.size() == 1 && area1.surfaces[0].indices.size() == 3;

    // The panel reads its entity's parms, so its merged surface keeps them: green, the rest id's
    // spawn defaults. The wall draws with the world's.
    ShaderParms green = WorldShaderParms();
    green[0] = 0.0f;
    green[2] = 0.0f;
    passed = passed && stats.parmSets == 1 && proc.parmSets.size() == 1 && proc.parmSets[0] == green && area0.surfaces.size() == 2 &&
             area0.surfaces[1].parms == 1 && area0.surfaces[0].parms == 0 && SurfaceParms(proc, area0.surfaces[1]) == green &&
             SurfaceParms(proc, area0.surfaces[0]) == WorldShaderParms();
    const ShaderParms spawned = EntityShaderParms(StaticEntity("func_static_9", { { "shaderparm7", "1" }, { "shaderparm3", "0.5" } }));
    passed = passed && spawned[0] == 1.0f && spawned[3] == 0.5f && spawned[7] == 1.0f && spawned[11] == 0.0f;

    // The entities the areas now draw, in map order: func_static_1 whole, func_static_4 but for its
    // flare (surface 1).
    passed = passed && stats.mergedEntities == 2 && proc.mergedEntities.size() == 2 && proc.mergedEntities[0].name == "func_static_1" &&
             proc.mergedEntities[0].model == "func_static_1" && !proc.mergedEntities[0].partial && proc.mergedEntities[0].surfaces == 0xFFFFFFFFU &&
             Near(proc.mergedEntities[0].origin[0], 100.0f, 1e-6f) && Near(proc.mergedEntities[0].axis[0][0], -1.0f, 1e-6f) &&
             proc.mergedEntities[1].name == "func_static_4" && proc.mergedEntities[1].partial && proc.mergedEntities[1].surfaces == 1U;

    if (passed)
    {
        const ProcVertex & turned = area0.surfaces[0].vertices[4];
        const ProcVertex & far = area1.surfaces[0].vertices[0];
        passed = Near(turned.position[0], 150.0f, 1e-3f) && Near(turned.position[1], -8.0f, 1e-3f) && Near(turned.position[2], 0.0f, 1e-3f) &&
                 Near(turned.normal[0], -1.0f, 1e-5f) && Near(far.position[0], -50.0f, 1e-3f) && area0.surfaces[0].indices[3] == 3;
    }

    return Check(passed, "static func_static models merge into their areas");
}

// A GUI prop merges but for its GUI surface; a skinned one with its skin's materials (named with the
// .skin extension, as maps do); one naming no declared skin stays out.
static bool GuiAndSkinnedModels()
{
    std::map<std::string, MaterialInfo> materials;
    std::map<std::string, Skin> skins;
    std::string error;
    const bool scanned = ScanMaterials("textures/wall { diffusemap textures/wall_d }\n"
                                       "textures/rust { diffusemap textures/rust_d }\n"
                                       "textures/screen { guiSurf entity translucent }\n"
                                       "textures/screen2 { guiSurf entity2 }\n"
                                       "textures/filescreen { guiSurf guis/Lobby.gui }\n",
                                       materials, error) &&
                         ScanSkins("// a comment\nskin skins/rusty\n{\n model models/crate.lwo\n textures/wall textures/rust\n}\n"
                                   "skins/any { * textures/rust }\n",
                                   skins, error);

    if (!scanned || !materials.at("textures/screen").gui || materials.at("textures/wall").gui || materials.at("textures/screen").entityGui != 1 ||
        materials.at("textures/screen2").entityGui != 2 || materials.at("textures/filescreen").entityGui != 0 ||
        materials.at("textures/filescreen").guiFile != "guis/lobby.gui" || skins.size() != 2 ||
        skins.at("skins/rusty").remaps.size() != 1 || !skins.at("skins/any").remaps[0].first.empty())
    {
        std::fprintf(stderr, "materials or skins: %s\n", error.c_str());
        return Check(false, "GUI and skinned func_static models merge");
    }

    ProcFile proc;
    proc.areaCount = 2;
    proc.nodes.push_back(ProcNode{ { 1.0f, 0.0f, 0.0f, 0.0f }, { -1, -2 } });
    proc.models.push_back(ProcModel{ "_area0", {} });
    proc.models.push_back(ProcModel{ "_area1", {} });

    for (const char * name : { "func_static_1", "func_static_2", "func_static_3" })
    {
        proc.models.push_back(ProcModel{ name, { ProcSurface{ "textures/wall", {}, {} }, ProcSurface{ "textures/screen", {}, {} } } });

        for (ProcSurface & surface : proc.models.back().surfaces)
        {
            AddTriangle(surface, { 0.0f, 0.0f, 0.0f }, { 0.0f, 8.0f, 0.0f }, { 0.0f, 0.0f, 8.0f });
        }

        // The screen's UVs: S along y, T along z, the whole GUI on the triangle's square.
        std::vector<ProcVertex> & screen = proc.models.back().surfaces[1].vertices;
        screen[1].uv = { 1.0f, 0.0f };
        screen[2].uv = { 0.0f, 1.0f };
    }

    const std::vector<MapEntity> entities = {
        StaticEntity("func_static_1", { { "origin", "50 0 0" }, { "gui", "guis/screens/monitor.gui" } }),
        StaticEntity("func_static_2", { { "origin", "50 0 0" }, { "skin", "skins/Rusty.skin" } }),
        StaticEntity("func_static_3", { { "origin", "50 0 0" }, { "skin", "skins/missing" } }),
    };
    const LightContext context = MakeLightContext(entities, "");
    StaticModelStats stats;
    bool passed = MergeStaticModels(proc, entities, context, materials, stats, error, nullptr, &skins);

    // Both merge in part (the screens stay with their entities); the third keeps its model whole.
    const ProcModel & area0 = proc.models[0];
    passed = passed && stats.partial == 2 && stats.merged == 0 && stats.kept["skin"] == 1 && proc.mergedEntities.size() == 2 &&
             proc.mergedEntities[0].partial && proc.mergedEntities[0].surfaces == 1U && proc.mergedEntities[1].surfaces == 1U &&
             area0.surfaces.size() == 2 && area0.surfaces[0].material == "textures/wall" && area0.surfaces[1].material == "textures/rust";
    // Each merged entity's screen is a GUI surface: the GUI's 640 across y's 8 units, its 480 up z's,
    // facing -x, from the model's origin (R_SurfaceToTextureAxis).
    passed = passed && stats.guiSurfaces == 2 && stats.guiSurfacesLeftOut == 0 && proc.guiSurfaces.size() == 2 &&
             proc.guiSurfaces[0].entity == "func_static_1" && proc.guiSurfaces[1].entity == "func_static_2" && proc.guiSurfaces[0].gui == 1;

    for (const ProcGuiSurface & gui : proc.guiSurfaces)
    {
        passed = passed && Near(gui.rows[0][1], 8.0f / 640.0f, 1e-7f) && gui.rows[0][0] == 0.0f && gui.rows[0][2] == 0.0f &&
                 Near(gui.rows[1][2], 8.0f / 480.0f, 1e-7f) && gui.rows[1][0] == 0.0f && gui.rows[1][1] == 0.0f &&
                 Near(gui.rows[2][0], -1.0f, 1e-6f) && gui.rows[3] == std::array<float, 3>{ 0.0f, 0.0f, 0.0f };
    }

    passed = passed && CanonicalDeclName("Skins\\Rusty.Skin") == "skins/rusty" && RemapBySkin(skins.at("skins/any"), "textures/x") == "textures/rust" &&
             RemapBySkin(skins.at("skins/rusty"), "textures/x") == "textures/x";
    return Check(passed, "GUI and skinned func_static models merge");
}

// A func_static whose inline model is only its screen: the static merge keeps it whole and the drawn
// entities' pass places it, and its GUI is recorded once (a second record redrew it on the same spot).
static bool GuiOnlyModelRecordedOnce()
{
    std::map<std::string, MaterialInfo> materials;
    std::string error;
    const bool scanned = ScanMaterials("textures/screen { guiSurf entity translucent }\n", materials, error);
    ProcFile proc;
    proc.areaCount = 2;
    proc.nodes.push_back(ProcNode{ { 1.0f, 0.0f, 0.0f, 0.0f }, { -1, -2 } });
    proc.models.push_back(ProcModel{ "_area0", {} });
    proc.models.push_back(ProcModel{ "_area1", {} });
    proc.models.push_back(ProcModel{ "func_static_9", { ProcSurface{ "textures/screen", {}, {} } } });
    AddTriangle(proc.models.back().surfaces[0], { 0.0f, 0.0f, 0.0f }, { 0.0f, 8.0f, 0.0f }, { 0.0f, 0.0f, 8.0f });
    std::vector<ProcVertex> & screen = proc.models.back().surfaces[0].vertices;
    screen[1].uv = { 1.0f, 0.0f };
    screen[2].uv = { 0.0f, 1.0f };
    const std::vector<MapEntity> entities = { StaticEntity("func_static_9", { { "origin", "50 0 0" }, { "gui", "guis/screens/monitor.gui" } }) };
    const LightContext context = MakeLightContext(entities, "");
    StaticModelStats stats;
    StaticModelStats placedStats;
    bool passed = scanned && MergeStaticModels(proc, entities, context, materials, stats, error, nullptr, nullptr) && stats.kept["surfaces"] == 1 &&
                  proc.guiSurfaces.size() == 1;
    passed = passed && PlaceEntityModels(proc, entities, materials, placedStats, error, nullptr, nullptr) && proc.guiSurfaces.size() == 1 &&
             proc.guiSurfaces[0].entity == "func_static_9" && proc.guiSurfaces[0].gui == 1;
    return Check(passed, "a GUI-only inline model's GUI is recorded once");
}

// A GUI file's strings and includes, past its comments, and the canonical names the cook looks up.
static bool GuiReferenceScan()
{
    GuiReferences references;
    std::string error;
    const char * const text = "#include \"guis/common/frame.guifragment\"\n"
                              "windowDef Desktop // \"not this\"\n"
                              "{\n  background \"guis/assets/Comm/Logo1.tga\"\n /* \"nor this\" */\n"
                              "  onTime 0 { set \"Roq::background\" \"gui/marscity/dropship\" ; }\n}\n";
    bool passed = ScanGuiReferences(text, references, error) && references.includes == std::vector<std::string>{ "guis/common/frame.guifragment" } &&
                  references.strings == std::vector<std::string>{ "guis/assets/Comm/Logo1.tga", "Roq::background", "gui/marscity/dropship" };
    passed = passed && GuiMaterialName("guis\\Assets\\Comm/Logo1.TGA") == "guis/assets/comm/logo1" &&
             GuiMaterialName("gui/marscity/dropship") == "gui/marscity/dropship" && GuiMaterialName("guis/v1.5/name") == "guis/v1";
    passed = passed && !ScanGuiReferences("windowDef { background \"open", references, error) &&
             !ScanGuiReferences("/* never closed", references, error);
    return Check(passed, "GUI files' strings and includes are scanned for their materials");
}

// A GUI font's atlas material, through the language file's aliases as idFont::RemapFont follows them.
static bool GuiFontMaterials()
{
    std::map<std::string, std::string> aliases;
    std::string error;
    const char * const text = "// fonts\n{\n\t\"#font_\"\t\"Chainlink_Semi-Bold\"\n\t\"#Font_Micro\" \"MicrogrammaDBolExt\"\n"
                              "\t\"#font_an\" \"Arial_Narrow\"\n\t\"#str_1\" \"say \\\"hi\\\"\"\n\t\"#font_loop\" \"loop\"\n}\n";
    bool passed = ReadFontAliases(text, aliases, error) && aliases.size() == 4 && aliases.at("micro") == "MicrogrammaDBolExt" &&
                  aliases.at("") == "Chainlink_Semi-Bold";
    // The default font's dash becomes an underscore; Arial_Narrow, id's default, maps nowhere; a name
    // the dictionary does not alias loads itself; a cycle stops.
    passed = passed && GuiFontMaterial("", aliases) == "newfonts/chainlink_semi_bold/48" &&
             GuiFontMaterial("fonts/micro", aliases) == "newfonts/microgrammadbolext/48" &&
             GuiFontMaterial("fonts/an", aliases) == "newfonts/arial_narrow/48" && GuiFontMaterial("fonts/Other", aliases) == "newfonts/other/48" &&
             GuiFontMaterial("fonts/loop", aliases) == "newfonts/loop/48";
    passed = passed && !ReadFontAliases("{ \"#font_x\" \"open", aliases, error) && !ReadFontAliases("/* open", aliases, error);
    return Check(passed, "GUI fonts resolve to their atlases' materials through the language file");
}

// The rigid entities the merge leaves draw whole at their rest pose, in the area holding their origin,
// in surfaces of their own; a trigger and a hidden mover do not.
static bool RigidEntityModels()
{
    std::map<std::string, MaterialInfo> materials;
    std::string error;
    const bool scanned = ScanMaterials("textures/door { diffusemap textures/door_d }\n", materials, error);
    ProcFile proc;
    proc.areaCount = 2;
    proc.nodes.push_back(ProcNode{ { 1.0f, 0.0f, 0.0f, 0.0f }, { -1, -2 } });
    proc.models.push_back(ProcModel{ "_area0", {} });
    proc.models.push_back(ProcModel{ "_area1", {} });

    for (const char * name : { "func_door_1", "trigger_once_1", "func_mover_1" })
    {
        // A door straddling the plane x = 0: one triangle each side of it.
        proc.models.push_back(ProcModel{ name, { ProcSurface{ "textures/door", {}, {} } } });
        AddTriangle(proc.models.back().surfaces[0], { 10.0f, 0.0f, 0.0f }, { 10.0f, 8.0f, 0.0f }, { 10.0f, 0.0f, 8.0f });
        AddTriangle(proc.models.back().surfaces[0], { -30.0f, 0.0f, 0.0f }, { -30.0f, 8.0f, 0.0f }, { -30.0f, 0.0f, 8.0f });
    }

    std::vector<MapEntity> entities(3);
    entities[0].keys = { { "classname", "func_door" }, { "name", "func_door_1" }, { "model", "func_door_1" }, { "origin", "16 0 0" } };
    entities[1].keys = { { "classname", "trigger_once" }, { "name", "trigger_once_1" }, { "model", "trigger_once_1" }, { "origin", "16 0 0" } };
    entities[2].keys = { { "classname", "func_mover" }, { "name", "func_mover_1" }, { "model", "func_mover_1" }, { "origin", "16 0 0" }, { "hide", "1" } };
    StaticModelStats stats;
    bool passed = scanned && PlaceEntityModels(proc, entities, materials, stats, error, nullptr, nullptr);

    // Both triangles in area 0 (the origin's, x = 16 > 0), in one surface of the door's own.
    const ProcModel & area0 = proc.models[0];
    passed = passed && stats.drawnEntities == 1 && stats.drawnTriangles == 2 && stats.drawnKept["hidden"] == 1 && proc.mergedEntities.size() == 1 &&
             proc.mergedEntities[0].drawn && proc.mergedEntities[0].area == 0 && proc.mergedEntities[0].name == "func_door_1" &&
             area0.surfaces.size() == 1 && proc.models[1].surfaces.empty() && area0.surfaces[0].entity == 1 && area0.surfaces[0].vertexLit &&
             area0.surfaces[0].indices.size() == 6 && Near(area0.surfaces[0].vertices[3].position[0], -14.0f, 1e-4f);
    return Check(passed, "rigid entities draw whole at their rest pose");
}

// Moveables and items whose class gives their model draw it whole, with their class's keys under
// their own through "inherit"; a monster's class does not, and nothing does without the defs.
static bool ClassModelEntities()
{
    std::map<std::string, MaterialInfo> materials;
    EntityDefs defs;
    std::string error;
    const bool scanned = ScanMaterials("textures/can { diffusemap textures/can_d }\n", materials, error) &&
                         ParseEntityDefs("entityDef moveable_base { \"spawnclass\" \"idMoveable\" \"model\" \"base_model\" }\n"
                                         "entityDef moveable_can { \"inherit\" \"moveable_base\" \"model\" \"can_model\" "
                                         "\"editor_color\" \"1 0 0\" }\n"
                                         "entityDef ammo_small { \"spawnclass\" \"idItem\" \"model\" \"ammo_model\" }\n"
                                         "entityDef monster_x { \"spawnclass\" \"idAI\" \"model\" \"monster_model\" }\n",
                                         defs, error);
    ProcFile proc;
    proc.areaCount = 1;
    proc.nodes.push_back(ProcNode{ { 1.0f, 0.0f, 0.0f, -1000.0f }, { -1, -1 } });
    proc.models.push_back(ProcModel{ "_area0", {} });

    for (const char * name : { "can_model", "ammo_model", "ammo_override", "monster_model" })
    {
        proc.models.push_back(ProcModel{ name, { ProcSurface{ "textures/can", {}, {} } } });
        AddTriangle(proc.models.back().surfaces[0], { 0.0f, 0.0f, 0.0f }, { 0.0f, 8.0f, 0.0f }, { 0.0f, 0.0f, 8.0f });
    }

    std::vector<MapEntity> entities(4);
    entities[0].keys = { { "classname", "moveable_can" }, { "name", "can_1" }, { "origin", "16 0 0" } };
    entities[1].keys = { { "classname", "ammo_small" }, { "name", "ammo_1" }, { "origin", "16 0 0" } };
    entities[2].keys = { { "classname", "ammo_small" }, { "name", "ammo_2" }, { "model", "ammo_override" }, { "origin", "16 0 0" } };
    entities[3].keys = { { "classname", "monster_x" }, { "name", "monster_1" }, { "origin", "16 0 0" } };
    ProcFile without = proc;
    StaticModelStats stats;
    StaticModelStats withoutStats;
    bool passed = scanned && PlaceEntityModels(proc, entities, materials, stats, error, nullptr, nullptr, &defs) &&
                  PlaceEntityModels(without, entities, materials, withoutStats, error, nullptr, nullptr);

    // The can's model is its own class's, not its parent's; the second ammo keeps the map's model.
    passed = passed && stats.drawnEntities == 3 && stats.drawnClassEntities == 3 && proc.mergedEntities.size() == 3 &&
             proc.mergedEntities[0].name == "can_1" && proc.mergedEntities[0].model == "can_model" && proc.mergedEntities[0].drawn &&
             proc.mergedEntities[1].model == "ammo_model" && proc.mergedEntities[2].model == "ammo_override" &&
             proc.models[0].surfaces.size() == 3 && withoutStats.drawnEntities == 0 && without.mergedEntities.empty();
    return Check(passed, "moveables and items draw their class's model whole");
}

// Only whole merges that nothing names and whose keys place and draw their model fold; an inline
// model's key naming its own entity does not count.
static bool FoldedEntities()
{
    ProcFile proc;
    const auto Record = [](const char * name, bool partial, bool drawn)
    {
        ProcMergedEntity record;
        record.name = name;
        record.model = name;
        record.surfaces = partial ? 1U : 0xFFFFFFFFU;
        record.partial = partial;
        record.drawn = drawn;
        return record;
    };
    proc.mergedEntities = { Record("func_static_1", false, false), Record("func_static_2", false, false), Record("func_static_3", false, false),
                            Record("func_static_4", true, false),  Record("func_static_5", false, false), Record("func_door_6", false, true),
                            Record("func_static_7", false, false), Record("Func_Static_8", false, false) };

    std::vector<MapEntity> entities = {
        StaticEntity("func_static_1", { { "origin", "0 0 0" }, { "rotation", "1 0 0 0 1 0 0 0 1" }, { "solid", "0" }, { "shaderparm5", "1" } }),
        StaticEntity("func_static_2", { { "origin", "0 0 0" } }),
        StaticEntity("func_static_3", { { "s_shader", "hum" } }),
        StaticEntity("func_static_4", {}),
        StaticEntity("func_static_5", {}),
        StaticEntity("func_static_7", { { "model", "models/props/crate.lwo" }, { "_color", "1 0 0" }, { "skin", "skins/crate" } }),
        StaticEntity("Func_Static_8", {}),
    };
    MapEntity trigger;
    trigger.keys = { { "classname", "trigger_once" }, { "name", "trigger_1" }, { "target", "func_static_9" }, { "call", " func_static_2 " } };
    entities.push_back(trigger);
    MapEntity door;
    door.keys = { { "classname", "func_door" }, { "name", "func_door_6" }, { "model", "func_door_6" } };
    entities.push_back(door);

    const LightContext context = MakeLightContext(entities, "void main() { sys.getEntity( \"func_static_5\" ).hide(); }");
    StaticModelStats stats;
    MarkFoldedEntities(proc, entities, context, stats);

    const std::vector<bool> expected = { true, false, false, false, false, false, true, true };
    bool passed = proc.mergedEntities.size() == expected.size();

    for (std::size_t index = 0; passed && index < expected.size(); ++index)
    {
        passed = proc.mergedEntities[index].folded == expected[index];
    }

    passed = passed && stats.foldedEntities == 3 && stats.foldKept.size() == 3 && stats.foldKept["named"] == 1 && stats.foldKept["keys"] == 1 &&
             stats.foldKept["scripted"] == 1;
    return Check(passed, "whole merges nothing names fold");
}

} // namespace

int main()
{
    bool passed = Expressions();
    passed = LightMaterials() && passed;
    passed = Entities() && passed;
    passed = Classes() && passed;
    passed = Evaluation() && passed;
    passed = Bake() && passed;
    passed = LayerBake() && passed;
    passed = GrateShadow() && passed;
    passed = PatternedLight() && passed;
    passed = Probes() && passed;
    passed = ChromaSubdivision() && passed;
    passed = StaticModels() && passed;
    passed = GuiAndSkinnedModels() && passed;
    passed = GuiOnlyModelRecordedOnce() && passed;
    passed = GuiReferenceScan() && passed;
    passed = GuiFontMaterials() && passed;
    passed = RigidEntityModels() && passed;
    passed = ClassModelEntities() && passed;
    passed = FoldedEntities() && passed;

    if (!passed)
    {
        return 1;
    }

    std::puts("Lighting tests passed.");
    return 0;
}
