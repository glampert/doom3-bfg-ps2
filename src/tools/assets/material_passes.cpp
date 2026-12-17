// ================================================================================================
// File: material_passes.cpp
// Brief: Compile world materials into the base pass and additive passes the PS2 draws.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/material_passes.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace assets
{
namespace
{

// A folded operand: a constant, or the node that computes it.
struct Folded
{
    std::optional<float> constant;
    std::uint16_t node = 0;
};

// Evaluates one operator on constants exactly as the tool's evaluator (and id's) does.
static float Apply(ExpressionOp op, float a, float b)
{
    MaterialExpression expression;
    ExpressionNode left;
    left.value = a;
    ExpressionNode right;
    right.value = b;
    ExpressionNode node;
    node.op = op;
    node.a = 0;
    node.b = 1;
    expression.nodes = { left, right, node };
    expression.root = 2;
    return EvaluateExpression(expression, ExpressionInputs{});
}

static float Lookup(const std::string & table, float index, const MaterialTables & tables)
{
    MaterialExpression expression;
    ExpressionNode operand;
    operand.value = index;
    ExpressionNode node;
    node.op = ExpressionOp::Table;
    node.a = 0;
    node.table = table;
    expression.nodes = { operand, node };
    expression.root = 1;
    ExpressionInputs inputs;
    inputs.tables = &tables;
    return EvaluateExpression(expression, inputs);
}

class Folder
{
public:
    Folder(const MaterialExpression & expression, const ShaderParms & parms, const MaterialTables & tables, PlannedPass & pass)
        : m_expression(expression)
        , m_parms(parms)
        , m_tables(tables)
        , m_pass(pass)
    {
    }

    // False when the pass would take more nodes than the target evaluates. A node folds once: the
    // expressions a texture matrix's entries share (its sine, cosine, time) take their nodes once.
    bool Fold(int index, Folded & output)
    {
        if (m_folded.size() != m_expression.nodes.size())
        {
            m_folded.assign(m_expression.nodes.size(), std::nullopt);
        }

        std::optional<Folded> & cached = m_folded[static_cast<std::size_t>(index)];

        if (cached)
        {
            output = *cached;
            return true;
        }

        if (!FoldNode(index, output))
        {
            return false;
        }

        cached = output;
        return true;
    }

    // A folded operand as a node index, a constant becoming a node.
    std::uint16_t Materialize(const Folded & folded)
    {
        if (!folded.constant)
        {
            return folded.node;
        }

        D3txNode node;
        node.value = *folded.constant;
        Folded output;
        return Emit(node, "", output) ? output.node : kD3txNoNode;
    }

private:
    bool FoldNode(int index, Folded & output)
    {
        const ExpressionNode & entry = m_expression.nodes[static_cast<std::size_t>(index)];

        switch (entry.op)
        {
            case ExpressionOp::Constant:
                output.constant = entry.value;
                return true;
            case ExpressionOp::Parm:
            {
                if (!m_pass.keepParms || entry.index < 0 || entry.index >= kD3txMaxParms)
                {
                    output.constant = m_pass.keepParms ? 0.0f : m_parms[static_cast<std::size_t>(entry.index)];
                    return true;
                }

                D3txNode node;
                node.op = static_cast<std::uint8_t>(ExpressionOp::Parm);
                node.a = static_cast<std::uint16_t>(entry.index);
                return Emit(node, "", output);
            }
            case ExpressionOp::Global:
            case ExpressionOp::Sound:
                // The world's views carry no global parms, and no sound drives world surfaces.
                output.constant = 0.0f;
                return true;
            case ExpressionOp::Time:
            {
                D3txNode node;
                node.op = static_cast<std::uint8_t>(ExpressionOp::Time);
                return Emit(node, "", output);
            }
            case ExpressionOp::Table:
            {
                Folded operand;

                if (!Fold(entry.a, operand))
                {
                    return false;
                }

                const auto found = m_tables.find(entry.table);

                // An undeclared table, or one of under two values, reads 1 (idDeclTable).
                if (found == m_tables.end() || found->second.values.size() < 3)
                {
                    output.constant = 1.0f;
                    return true;
                }

                if (operand.constant)
                {
                    output.constant = Lookup(entry.table, *operand.constant, m_tables);
                    return true;
                }

                D3txNode node;
                node.op = static_cast<std::uint8_t>(ExpressionOp::Table);
                node.flags = static_cast<std::uint8_t>((found->second.snap ? kD3txTableSnap : 0U) | (found->second.clamp ? kD3txTableClamp : 0U));
                node.a = operand.node;
                node.count = static_cast<std::uint16_t>(found->second.values.size());
                return Emit(node, entry.table, output);
            }
            default:
                break;
        }

        Folded a;
        Folded b;

        if (!Fold(entry.a, a) || !Fold(entry.b, b))
        {
            return false;
        }

        if (a.constant && b.constant)
        {
            output.constant = Apply(entry.op, *a.constant, *b.constant);
            return true;
        }

        // Identities (the EE has no infinity or NaN for them to change): x * 0, x * 1, x + 0, x - 0.
        const auto Is = [](const Folded & value, float constant)
        {
            return value.constant && *value.constant == constant;
        };

        if (entry.op == ExpressionOp::Multiply && (Is(a, 0.0f) || Is(b, 0.0f)))
        {
            output = {};
            output.constant = 0.0f;
            return true;
        }

        if ((entry.op == ExpressionOp::Multiply && Is(a, 1.0f)) || (entry.op == ExpressionOp::Add && Is(a, 0.0f)))
        {
            output = b;
            return true;
        }

        if (((entry.op == ExpressionOp::Multiply && Is(b, 1.0f)) || ((entry.op == ExpressionOp::Add || entry.op == ExpressionOp::Subtract) && Is(b, 0.0f))))
        {
            output = a;
            return true;
        }

        const std::uint16_t left = Materialize(a);
        const std::uint16_t right = Materialize(b);

        if (left == kD3txNoNode || right == kD3txNoNode)
        {
            return false;
        }

        D3txNode node;
        node.op = static_cast<std::uint8_t>(entry.op);
        node.a = left;
        node.b = right;
        return Emit(node, "", output);
    }

    bool Emit(const D3txNode & node, const std::string & table, Folded & output)
    {
        if (m_pass.nodes.size() >= kD3txMaxNodesPerPass)
        {
            return false;
        }

        output.constant.reset();
        output.node = static_cast<std::uint16_t>(m_pass.nodes.size());
        m_pass.nodes.push_back(node);
        m_pass.nodeTables.push_back(table);
        return true;
    }

    const MaterialExpression & m_expression;
    const ShaderParms & m_parms;
    const MaterialTables & m_tables;
    PlannedPass & m_pass;
    std::vector<std::optional<Folded> > m_folded;
};

static bool SameExpression(const MaterialExpression & a, const MaterialExpression & b)
{
    if (a.root != b.root || a.nodes.size() != b.nodes.size())
    {
        return false;
    }

    for (std::size_t index = 0; index < a.nodes.size(); ++index)
    {
        const ExpressionNode & x = a.nodes[index];
        const ExpressionNode & y = b.nodes[index];

        if (x.op != y.op || x.value != y.value || x.index != y.index || x.a != y.a || x.b != y.b || x.table != y.table)
        {
            return false;
        }
    }

    return true;
}

static float EvaluateConstant(const MaterialExpression & expression, const ShaderParms & parms, const MaterialTables & tables, float fallback)
{
    ExpressionInputs inputs;
    std::copy(parms.begin(), parms.end(), inputs.parms.begin());
    inputs.tables = &tables;
    return EvaluateExpression(expression, inputs, fallback);
}

// A translucent material's stage as a pass over the frame: its blend and what its texture holds,
// or why it draws none. id lights a translucent material's diffuse stage over the surface below
// (ONE, ONE): an add of the diffuse with the vertex colours, which carry the cook's light. The GS
// multiplies the frame only by an alpha, so a multiply stage takes its image's luminance there, and
// a darken stage (GL_ZERO with one minus the source) draws Cd - Cd x As, which a decal's fade (its
// vertex colours toward zero) takes back to the frame as it was.
static const char * TranslucentBlend(const MaterialStage & stage, PlannedPass & planned)
{
    const std::string & blend = stage.blend;

    if (blend == "diffusemap")
    {
        planned.pass.flags = static_cast<std::uint8_t>(planned.pass.flags | kD3txPassVertexColor);
        planned.source = PassImage::Diffuse;
    }
    else if (blend == "filter" || blend == "gl_dst_color,gl_zero" || blend == "gl_zero,gl_src_color")
    {
        planned.pass.blend = kD3txBlendMultiply;
        planned.source = PassImage::Luminance;
    }
    else if (blend == "gl_zero,gl_one_minus_src_color")
    {
        planned.pass.blend = kD3txBlendDarken;
        planned.source = PassImage::Luminance;
    }
    else if (blend == "gl_zero,gl_one_minus_src_alpha")
    {
        planned.pass.blend = kD3txBlendDarken;
        planned.pass.flags = static_cast<std::uint8_t>(planned.pass.flags | kD3txPassFadeAlpha);
        planned.source = PassImage::Alpha;
    }
    else if (blend == "blend" || blend == "gl_src_alpha,gl_one_minus_src_alpha")
    {
        planned.pass.blend = kD3txBlendAlpha;
        planned.source = PassImage::Alpha;
    }
    else if (blend != "add" && blend != "gl_one,gl_one")
    {
        return blend.empty() ? "no blend: it replaces the frame" : "a blend the GS cannot draw";
    }

    return nullptr;
}

// Why a stage draws no pass, or null when it does: 'translucent' for a translucent material's stages
// (TranslucentBlend), else an opaque material's additive stage.
static const char * PassRefusal(const MaterialStage & stage, bool translucent, PlannedPass & planned)
{
    if (translucent)
    {
        const char * refusal = stage.special ? "a cube map, texgen, video, render map or program" : TranslucentBlend(stage, planned);

        if (refusal != nullptr)
        {
            return refusal;
        }
    }
    else if (stage.blend != "add" && stage.blend != "gl_one,gl_one")
    {
        return "a blend other than add";
    }

    if (stage.special)
    {
        return "a cube map, texgen, video, render map or program";
    }

    // id's _quadratic (its flares') and the PS2's blob shadow and light glow are the intrinsic images the cook
    // makes (QuadraticImage).
    if (stage.map.empty() || (stage.map[0] == '_' && stage.map != "_quadratic" && stage.map != "_ps2blobshadow" && stage.map != "_ps2lightglow"))
    {
        return "no image, or an intrinsic one";
    }

    if (stage.alphaTest)
    {
        return "an alpha test";
    }

    return nullptr;
}

// A cube map reflected off the surface (texgen reflect) and added, over the frame or weighted by the
// frame's alpha (gl_dst_alpha, gl_one): the GS has no reflection vector, so it adds the cube's average.
static bool ReflectionStage(const MaterialStage & stage)
{
    return !stage.cubeMap.empty() && stage.texgen == "reflect" && !stage.rendered && !stage.alphaTest &&
           (stage.blend == "add" || stage.blend == "gl_one,gl_one" || stage.blend == "gl_dst_alpha,gl_one");
}

// The maskcolor stage whose alpha a gl_dst_alpha reflection at 'index' reads (the last before it, its
// image a plain one), or -1: none, or the stage is no such reflection.
static int ReflectionMask(const MaterialInfo & material, std::size_t index)
{
    const MaterialStage & stage = material.stages[index];

    if (!ReflectionStage(stage) || stage.blend != "gl_dst_alpha,gl_one")
    {
        return -1;
    }

    for (std::size_t previous = index; previous-- > 0;)
    {
        const MaterialStage & mask = material.stages[previous];

        if (mask.maskColor)
        {
            return !mask.special && !mask.map.empty() && mask.map[0] != '_' && !mask.transformed && !mask.alphaTest ? static_cast<int>(previous) : -1;
        }
    }

    return -1;
}

// A reflection stage's pass (ReflectionStage), or why it draws none: a gl_dst_alpha one needs its mask.
static const char * ReflectionRefusal(const MaterialInfo & material, std::size_t index, PlannedPass & planned)
{
    const MaterialStage & stage = material.stages[index];
    const int mask = ReflectionMask(material, index);

    if (stage.blend == "gl_dst_alpha,gl_one" && mask < 0)
    {
        return "a reflection gated by a mask the cook cannot read";
    }

    planned.source = PassImage::Reflection;
    planned.image = mask >= 0 ? material.stages[static_cast<std::size_t>(mask)].map : std::string();
    planned.cube = stage.cubeMap;
    planned.cameraCube = stage.cameraCube;
    return nullptr;
}

// Folds a stage's texture matrix into its pass's nodes (kD3txPassMatrix); false when they would be
// too many. One that folds to the identity draws as none.
static bool FoldMatrix(const MaterialStage & stage, const ShaderParms & parms, const MaterialTables & tables, PlannedPass & planned)
{
    if (!stage.transformed)
    {
        return true;
    }

    static constexpr float kIdentity[6] = { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    Folder folder(stage.matrix, parms, tables, planned);
    std::array<Folded, 6> entries;
    bool identity = true;

    for (std::size_t entry = 0; entry < entries.size(); ++entry)
    {
        if (!folder.Fold(stage.matrixRoots[entry], entries[entry]))
        {
            return false;
        }

        identity = identity && entries[entry].constant && *entries[entry].constant == kIdentity[entry];
    }

    if (identity)
    {
        return true;
    }

    for (std::size_t entry = 0; entry < entries.size(); ++entry)
    {
        const std::uint16_t node = folder.Materialize(entries[entry]);

        if (node == kD3txNoNode)
        {
            return false;
        }

        planned.pass.matrixNodes[entry] = node;
    }

    planned.pass.flags = static_cast<std::uint8_t>(planned.pass.flags | kD3txPassMatrix);
    return true;
}

} // namespace

std::uint8_t PassColorByte(float value)
{
    return static_cast<std::uint8_t>(std::clamp(std::round(value * 128.0f), 0.0f, 255.0f));
}

MaterialPassPlan PlanMaterialPasses(const MaterialInfo & material, const ShaderParms & parms, const MaterialTables & tables, bool entityParms)
{
    MaterialPassPlan plan;

    if (material.diffuseStage >= 0)
    {
        const MaterialStage & diffuse = material.stages[static_cast<std::size_t>(material.diffuseStage)];

        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            plan.diffuseColor[channel] = std::clamp(EvaluateConstant(diffuse.color[channel], parms, tables, 1.0f), 0.0f, 2.0f);
        }

        if (diffuse.alphaTest)
        {
            const float reference = std::clamp(EvaluateConstant(diffuse.alphaTestValue, parms, tables, 0.5f), 0.0f, 1.0f);
            plan.alphaRef = static_cast<std::uint8_t>(std::round(reference * 128.0f));
        }
    }

    // A translucent material has no base pass: its stages draw over the frame. An alpha-tested one
    // draws opaque where it passes.
    const bool translucent = material.translucent && !material.alphaTest;

    // An eyeball deform's UVs are the mesh cook's (BakeEyeballDeform), its texture matrix the model
    // pass's at run time; the EE builds a sprite's and a tube's quads each view, their parms the
    // entity's (a muzzle flash's parm4, the time it fired). Every other deform rebuilds geometry the
    // PS2 does not.
    const bool eyeball = material.deform == "eyeball";
    const std::uint8_t deform = material.deform == "sprite" ? kD3txPassSprite : material.deform == "tube" ? kD3txPassTube : 0;

    const bool flare = entityParms && material.deform == "flare";

    // A mirror's stages draw as any translucent material's, over the reflection the PS2 draws in its
    // place first (OFFSCREEN_RENDERING.md).
    if (translucent && !material.deform.empty() && !eyeball && deform == 0 && !flare)
    {
        plan.skipped.push_back("a deform (" + material.deform + ")");
        return plan;
    }

    if (!translucent && (material.diffuseStage < 0 || material.translucent))
    {
        return plan;
    }

    // A reflection the GS stands in for (ReflectionStage) reads the mask an earlier maskcolor stage wrote:
    // that stage draws as part of it.
    std::vector<bool> masks(material.stages.size(), false);

    for (std::size_t index = 0; index < material.stages.size(); ++index)
    {
        const int mask = ReflectionMask(material, index);

        if (mask >= 0)
        {
            masks[static_cast<std::size_t>(mask)] = true;
        }
    }

    for (std::size_t index = 0; index < material.stages.size(); ++index)
    {
        const MaterialStage & stage = material.stages[index];

        if ((stage.blend == "diffusemap" && !translucent) || stage.blend == "bumpmap" || stage.blend == "specularmap" || masks[index])
        {
            continue;
        }

        PlannedPass planned;
        planned.stage = static_cast<int>(index);
        planned.image = stage.map;
        planned.keepParms = translucent && (deform != 0 || entityParms);
        planned.pass.flags = static_cast<std::uint8_t>((translucent ? deform : 0) | (translucent && entityParms ? kD3txPassEntity : 0));
        const char * refusal = ReflectionStage(stage) ? ReflectionRefusal(material, index, planned) : PassRefusal(stage, translucent, planned);

        if (refusal != nullptr)
        {
            plan.skipped.push_back("stage " + std::to_string(index) + " (" + stage.blend + " " + stage.map + "): " + refusal);
            continue;
        }

        bool fits = true;

        if (!stage.condition.Empty())
        {
            Folded condition;
            fits = Folder(stage.condition, parms, tables, planned).Fold(stage.condition.root, condition);

            if (fits && condition.constant && *condition.constant == 0.0f)
            {
                // Never drawn under these parms.
                continue;
            }

            planned.pass.condition = fits && !condition.constant ? condition.node : kD3txNoNode;
        }

        if (fits && !FoldMatrix(stage, parms, tables, planned))
        {
            plan.skipped.push_back("stage " + std::to_string(index) + " (" + stage.map + "): its texture matrix needs too many nodes");
            continue;
        }

        // A lit diffuse's colour is in the vertex colours with the light (the base pass's diffuse
        // colour, folded by the cook). A multiply stage's colour scales its alpha by its luminance,
        // a constant: the GS multiplies the frame by one value per pixel.
        if (fits && (planned.source == PassImage::Diffuse || planned.source == PassImage::Luminance))
        {
            std::array<float, 4> color = { 1.0f, 1.0f, 1.0f, 1.0f };
            bool constant = true;

            for (std::size_t channel = 0; channel < 4; ++channel)
            {
                Folded value;
                PlannedPass scratch;
                const MaterialExpression & expression = stage.color[channel];
                constant = constant && (expression.Empty() || (Folder(expression, parms, tables, scratch).Fold(expression.root, value) && value.constant));
                color[channel] = expression.Empty() || !value.constant ? 1.0f : *value.constant;
            }

            const float luminance = 0.299f * color[0] + 0.587f * color[1] + 0.114f * color[2];

            if (planned.source != PassImage::Diffuse && !constant)
            {
                plan.skipped.push_back("stage " + std::to_string(index) + " (" + stage.map + "): a multiply colour the GS cannot apply");
                continue;
            }

            if (planned.source != PassImage::Diffuse)
            {
                planned.pass.color[3] = PassColorByte(std::clamp(luminance, 0.0f, 1.0f));
                planned.tint = { std::clamp(color[0], 0.0f, 1.0f), std::clamp(color[1], 0.0f, 1.0f), std::clamp(color[2], 0.0f, 1.0f) };
            }

            planned.pass.nodeCount = static_cast<std::uint16_t>(planned.nodes.size());
            plan.passes.push_back(std::move(planned));
            continue;
        }

        for (std::size_t channel = 0; fits && channel < 4; ++channel)
        {
            const MaterialExpression & expression = stage.color[channel];

            if (expression.Empty())
            {
                planned.pass.color[channel] = 0x80;
                continue;
            }

            planned.pass.color[channel] = PassColorByte(EvaluateConstant(expression, parms, tables, 1.0f));

            // 'rgb' gives three channels one expression: they share its nodes.
            if (channel > 0 && SameExpression(expression, stage.color[channel - 1]))
            {
                planned.pass.colorNodes[channel] = planned.pass.colorNodes[channel - 1];
                continue;
            }

            Folded value;
            fits = Folder(expression, parms, tables, planned).Fold(expression.root, value);

            if (fits && !value.constant)
            {
                planned.pass.colorNodes[channel] = value.node;
            }
        }

        if (!fits)
        {
            plan.skipped.push_back("stage " + std::to_string(index) + " (" + stage.map + "): its expressions need too many nodes");
            continue;
        }

        const bool black = planned.pass.blend == kD3txBlendAdd && planned.pass.color[0] == 0 && planned.pass.color[1] == 0 &&
                           planned.pass.color[2] == 0 && planned.pass.colorNodes[0] == kD3txNoNode && planned.pass.colorNodes[1] == kD3txNoNode &&
                           planned.pass.colorNodes[2] == kD3txNoNode;

        if (black)
        {
            // Adds nothing.
            continue;
        }

        planned.pass.nodeCount = static_cast<std::uint16_t>(planned.nodes.size());
        plan.passes.push_back(std::move(planned));
    }

    return plan;
}

void AddPlannedPass(TexturePack & pack, const PlannedPass & planned, std::uint32_t texture, const MaterialTables & tables,
                    std::map<std::string, std::uint16_t> & tableOffsets)
{
    D3txPass pass = planned.pass;
    const auto base = static_cast<std::uint16_t>(pack.nodes.size());
    pass.texture = texture;
    pass.firstNode = base;
    pass.nodeCount = static_cast<std::uint16_t>(planned.nodes.size());
    pass.condition = pass.condition == kD3txNoNode ? kD3txNoNode : static_cast<std::uint16_t>(pass.condition + base);

    for (std::uint16_t & node : pass.colorNodes)
    {
        node = node == kD3txNoNode ? kD3txNoNode : static_cast<std::uint16_t>(node + base);
    }

    for (std::uint16_t & node : pass.matrixNodes)
    {
        node = node == kD3txNoNode ? kD3txNoNode : static_cast<std::uint16_t>(node + base);
    }

    for (std::size_t at = 0; at < planned.nodes.size(); ++at)
    {
        D3txNode entry = planned.nodes[at];
        const auto op = static_cast<ExpressionOp>(entry.op);

        if (op == ExpressionOp::Table)
        {
            const std::string & name = planned.nodeTables[at];
            auto offset = tableOffsets.find(name);

            if (offset == tableOffsets.end())
            {
                offset = tableOffsets.emplace(name, static_cast<std::uint16_t>(pack.tableValues.size())).first;
                const std::vector<float> & values = tables.at(name).values;
                pack.tableValues.insert(pack.tableValues.end(), values.begin(), values.end());
            }

            entry.a = static_cast<std::uint16_t>(entry.a + base);
            entry.b = offset->second;
        }
        else if (op != ExpressionOp::Constant && op != ExpressionOp::Time && op != ExpressionOp::Parm)
        {
            entry.a = static_cast<std::uint16_t>(entry.a + base);
            entry.b = static_cast<std::uint16_t>(entry.b + base);
        }

        pack.nodes.push_back(entry);
    }

    pack.passes.push_back(pass);
}

std::vector<float> EvaluatePlannedNodes(const PlannedPass & pass, const MaterialTables & tables, float time)
{
    std::vector<float> values(pass.nodes.size(), 0.0f);

    for (std::size_t index = 0; index < pass.nodes.size(); ++index)
    {
        const D3txNode & node = pass.nodes[index];
        const auto op = static_cast<ExpressionOp>(node.op);

        if (op == ExpressionOp::Constant)
        {
            values[index] = node.value;
        }
        else if (op == ExpressionOp::Time)
        {
            values[index] = time;
        }
        else if (op == ExpressionOp::Table)
        {
            values[index] = Lookup(pass.nodeTables[index], values[node.a], tables);
        }
        else
        {
            values[index] = Apply(op, values[node.a], values[node.b]);
        }
    }

    return values;
}

} // namespace assets
