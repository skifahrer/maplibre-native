#include <mln/mtl/context.hpp>
#include <mln/util/ktx2_image.hpp>

#include <dispatch/dispatch.h>

#include <cstdlib>

#include <Metal/MTLDevice.hpp>
#include <mln/gfx/shader_registry.hpp>
#include <mln/mtl/command_encoder.hpp>
#include <mln/mtl/drawable_builder.hpp>
#include <mln/mtl/dynamic_texture.hpp>
#include <mln/mtl/layer_group.hpp>
#include <mln/mtl/offscreen_texture.hpp>
#include <mln/mtl/renderer_backend.hpp>
#include <mln/mtl/renderable_resource.hpp>
#include <mln/mtl/texture2d.hpp>
#include <mln/mtl/tile_layer_group.hpp>
#include <mln/mtl/render_pass.hpp>
#include <mln/mtl/uniform_buffer.hpp>
#include <mln/mtl/upload_pass.hpp>
#include <mln/mtl/vertex_buffer_resource.hpp>
#include <mln/renderer/paint_parameters.hpp>
#include <mln/renderer/render_static_data.hpp>
#include <mln/renderer/render_target.hpp>
#include <mln/shaders/mtl/clipping_mask.hpp>
#include <mln/shaders/mtl/shader_program.hpp>
#include <mln/shaders/program_parameters.hpp>
#include <mln/util/traits.hpp>
#include <mln/util/std.hpp>
#include <mln/util/logging.hpp>
#include <mln/util/thread_pool.hpp>
#include <mln/util/hash.hpp>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cstring>

#include <array>

namespace mln {
namespace mtl {

// Maximum number of vertex attributes, per vertex descriptor
// 31 for Apple2-8, Mac2, per https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf
constexpr uint32_t maximumVertexBindingCount = 31;

Context::Context(RendererBackend& backend_)
    : gfx::Context(mtl::maximumVertexBindingCount),
      backend(backend_) {
    const auto& device = backend.getDevice();
    // 5MB2: RGBA from the same tiles tells the ASTC textures' cost from the tiles' timing.
    util::setASTCTextures(
        util::astcTexturesFor(device && device->supportsFamily(MTL::GPUFamilyApple2), std::getenv("MLN_KTX2_RGBA")));
}

Context::~Context() noexcept {
    if (cleanupOnDestruction) {
        backend.getThreadPool().runRenderJobs(true /* closeQueue */);
        performCleanup();

        emptyVertexBuffer.reset();
        dummyTexture.reset(); // before the resource check below, like the buffers
        tileVertexBuffer.reset();
        tileIndexBuffer.reset();
        clipMaskShader.reset();
        clipMaskDepthStencilState.reset();
        clipMaskPipelineState.reset();
        clipMaskUniformsBuffer.reset();
        stencilStateRenderable = nullptr;

        for (size_t i = 0; i < globalUniformBuffers.allocatedSize(); i++) {
            globalUniformBuffers.set(i, nullptr);
        }

#if !defined(NDEBUG)
        Log::Debug(Event::General, "Rendering Stats:\n" + stats.toString("\n"));
#endif
        assert(stats.isZero());
    }
}

const gfx::Texture2DPtr& Context::getDummyTexture() {
    if (!dummyTexture) {
        dummyTexture = createTexture2D();
        dummyTexture->setSamplerConfiguration({.filter = gfx::TextureFilterType::Nearest,
                                               .wrapU = gfx::TextureWrapType::Clamp,
                                               .wrapV = gfx::TextureWrapType::Clamp});
        const std::array<uint8_t, 4> pixel{};
        dummyTexture->upload(pixel.data(), Size{1, 1});
    }
    return dummyTexture;
}

void Context::beginFrame() {
    backend.getThreadPool().runRenderJobs();
}

void Context::endFrame() {}

std::unique_ptr<gfx::CommandEncoder> Context::createCommandEncoder() {
    return std::make_unique<CommandEncoder>(*this);
}

BufferResource Context::createBuffer(
    const void* data, std::size_t size, gfx::BufferUsageType, bool isIndexBuffer, bool persistent) const {
    return {const_cast<Context&>(*this), data, size, MTL::ResourceStorageModeShared, isIndexBuffer, persistent};
}

namespace {
ShaderFunctions makeShaderFunctions(MTL::Library* library,
                                    NS::Error* error,
                                    const std::string& vertexName,
                                    const std::string& fragmentName) {
    const auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    if (!library || error) {
        const auto errPtr = error ? error->localizedDescription()->utf8String() : nullptr;
        const auto errStr = (errPtr && errPtr[0]) ? ": " + std::string(errPtr) : std::string();
        return {.vertex = {}, .fragment = {}, .error = "compile failed" + errStr};
    }

    auto vertex = NS::TransferPtr(library->newFunction(NS::String::string(vertexName.c_str(), NS::UTF8StringEncoding)));
    if (!vertex) {
        return {.vertex = {}, .fragment = {}, .error = "missing vertex function " + vertexName};
    }

    MTLFunctionPtr fragment;
    if (!fragmentName.empty()) {
        fragment = NS::TransferPtr(
            library->newFunction(NS::String::string(fragmentName.c_str(), NS::UTF8StringEncoding)));
        if (!fragment) {
            return {.vertex = {}, .fragment = {}, .error = "missing fragment function " + fragmentName};
        }
    }
    return {.vertex = std::move(vertex), .fragment = std::move(fragment), .error = {}};
}
} // namespace

// If enabled, ubsan flags the implicit cast from assigning `NS::String*` to `NS::Object*` here
// as an alignment error.  The ObjC NSString allocations are cast to a C++ object pointer by
// `NS::Object::sendMessage`, and the alignment rules are different.  We assume that, because
// `NS::Object` does not use virtual methods and only serves as a way for C++ code to store
// and pass ObjC `id`s to `objc_msgSend`, this won't cause any real problems.
UniqueShaderProgram Context::createProgram(shaders::BuiltIn shaderID,
                                           std::string name,
                                           const std::string_view source,
                                           const std::string_view vertexName,
                                           const std::string_view fragmentName,
                                           const ProgramParameters& programParameters,
                                           const mln::unordered_map<std::string, std::string>& additionalDefines) {
    const auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());

    // No NSMutableDictionary?
    const auto& programDefines = programParameters.getDefines();
    const auto numDefines = programDefines.size() + additionalDefines.size();

    std::string defineStr;
    std::vector<const NS::Object*> rawDefines;
    rawDefines.reserve(2 * numDefines);
    const auto addDefine = [&rawDefines, &defineStr](const auto& pair) {
        const auto* nsKey = NS::String::string(pair.first.data(), NS::UTF8StringEncoding);
        const auto* nsVal = NS::String::string(pair.second.data(), NS::UTF8StringEncoding);
        rawDefines.insert(std::next(rawDefines.begin(), rawDefines.size() / 2), nsKey);
        rawDefines.insert(rawDefines.end(), nsVal);
        defineStr += "#define " + pair.first + " " + pair.second + "\n";
    };
    std::for_each(programDefines.begin(), programDefines.end(), addDefine);
    std::for_each(additionalDefines.begin(), additionalDefines.end(), addDefine);

    observer->onPreCompileShader(shaderID, gfx::Backend::Type::Metal, defineStr);

    const auto nsDefines = NS::Dictionary::dictionary(
        &rawDefines[numDefines], rawDefines.data(), static_cast<NS::UInteger>(numDefines));
    rawDefines.clear();

    auto options = NS::TransferPtr(MTL::CompileOptions::alloc()->init());
    options->setPreprocessorMacros(nsDefines);
    options->setFastMathEnabled(true);
    options->setLanguageVersion(MTL::LanguageVersion2_4);

    // TODO: Compile common code into a `LibraryTypeDynamic` to be used by other shaders
    // instead of duplicating that code in each and every shader compilation.
    // requires a check for iOS 14+
    // options->setLibraryType(MTL::LibraryTypeExecutable);

    // Allows use of the [[invariant]] attribute on position outputs to
    // guarantee that the GPU performs the calculations the same way.
    // requires a check for iOS 14+
#if MLN_WITH_PLUGINS
    // Multi-pass plugin layers rely on it: a depth-only pass and a color pass of the
    // same geometry come from separately compiled shaders.
    options->setPreserveInvariance(true);
#endif

    // TODO: Allow use of `LibraryOptimizationLevelSize` which "may also reduce compile time"
    // requires a check for iOS 16+
    // options->setOptimizationLevel(MTL::LibraryOptimizationLevelDefault);

    NS::String* nsSource = NS::String::string(
        source.data(), NS::UTF8StringEncoding); // NOLINT(bugprone-suspicious-stringview-data-usage)

    // Even the call that only starts a compile hashes the source and reads Metal's cache on its
    // caller, tens of milliseconds a program on an A10, so it leaves the render thread too.
    auto pending = std::make_shared<util::Pending<ShaderFunctions>>();
    const auto device = backend.getDevice();
    const auto keptSource = NS::RetainPtr(nsSource);
    const std::string vertex(vertexName);
    const std::string fragment(fragmentName);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const auto innerPool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
        device->newLibrary(
            keptSource.get(), options.get(), [pending, vertex, fragment](MTL::Library* library, NS::Error* error) {
                pending->set(makeShaderFunctions(library, error, vertex, fragment));
            });
    });

    auto onCompiled = [observer = observer, shaderID, name, defineStr](const ShaderFunctions& compiled) {
        if (compiled.vertex) {
            observer->onPostCompileShader(shaderID, gfx::Backend::Type::Metal, defineStr);
            return;
        }
        Log::Error(Event::Shader, name + " " + compiled.error);
        observer->onShaderCompileFailed(shaderID, gfx::Backend::Type::Metal, defineStr);
        assert(false);
    };
    return std::make_unique<ShaderProgram>(std::move(name), backend, std::move(pending), std::move(onCompiled));
}

MTLTexturePtr Context::createMetalTexture(MTLTextureDescriptorPtr textureDescriptor) const {
    return NS::TransferPtr(backend.getDevice()->newTexture(textureDescriptor.get()));
}

MTLSamplerStatePtr Context::createMetalSamplerState(MTLSamplerDescriptorPtr samplerDescriptor) const {
    return NS::TransferPtr(backend.getDevice()->newSamplerState(samplerDescriptor.get()));
}

void Context::performCleanup() {
    stats.numDrawCalls = 0;
    stats.numFrames++;
    clipMaskUniformsBufferUsed = false;
}

gfx::UniqueDrawableBuilder Context::createDrawableBuilder(std::string name) {
    return std::make_unique<DrawableBuilder>(std::move(name));
}

gfx::UniformBufferPtr Context::createUniformBuffer(const void* data, std::size_t size, bool persistent, bool /*ssbo*/) {
    return std::make_shared<UniformBuffer>(
        createBuffer(data, size, gfx::BufferUsageType::StaticDraw, /*isIndexBuffer=*/false, persistent));
}

UniqueUniformBufferArray Context::createLayerUniformBufferArray() {
    return std::make_unique<UniformBufferArray>();
}

gfx::ShaderProgramBasePtr Context::getGenericShader(gfx::ShaderRegistry& shaders, const std::string& name) {
    const auto shaderGroup = shaders.getShaderGroup(name);
    auto shader = shaderGroup ? shaderGroup->getOrCreateShader(*this, {}) : gfx::ShaderProgramBasePtr{};
    return std::static_pointer_cast<gfx::ShaderProgramBase>(std::move(shader));
}

TileLayerGroupPtr Context::createTileLayerGroup(int32_t layerIndex,
                                                std::size_t initialCapacity,
                                                std::string name,
                                                bool renderToTerrain) {
    auto tileLayerGroup = std::make_shared<TileLayerGroup>(
        layerIndex, initialCapacity, std::move(name), renderToTerrain);
    tileLayerGroup->setObserver(observer);
    return tileLayerGroup;
}

LayerGroupPtr Context::createLayerGroup(int32_t layerIndex,
                                        std::size_t initialCapacity,
                                        std::string name,
                                        bool renderToTerrain) {
    auto layerGroup = std::make_shared<LayerGroup>(layerIndex, initialCapacity, name, renderToTerrain);
    layerGroup->setObserver(observer);
    return layerGroup;
}

gfx::Texture2DPtr Context::createTexture2D() {
    return std::make_shared<Texture2D>(*this);
}

gfx::DynamicTexturePtr Context::createDynamicTexture(Size size, gfx::TexturePixelType pixelType) {
    return std::make_shared<DynamicTexture>(*this, size, pixelType);
}

RenderTargetPtr Context::createRenderTarget(const Size size,
                                            const gfx::TextureChannelDataType type,
                                            const bool stencil) {
    return std::make_shared<RenderTarget>(*this, size, type, stencil);
}

void Context::resetState(gfx::DepthMode, gfx::ColorMode) {}

bool Context::emplaceOrUpdateUniformBuffer(gfx::UniformBufferPtr& buffer,
                                           const void* data,
                                           std::size_t size,
                                           bool persistent) {
    if (buffer) {
        buffer->update(data, size);
        return false;
    } else {
        buffer = createUniformBuffer(data, size, persistent);
        return true;
    }
}

const BufferResource& Context::getTileVertexBuffer() {
    if (!tileVertexBuffer) {
        const auto vertices = RenderStaticData::tileVertices();
        tileVertexBuffer.emplace(createBuffer(vertices.data(),
                                              vertices.bytes(),
                                              gfx::BufferUsageType::StaticDraw,
                                              /*isIndexBuffer=*/true,
                                              /*persistent=*/true));
    }
    return *tileVertexBuffer;
}

const BufferResource& Context::getTileIndexBuffer() {
    if (!tileIndexBuffer) {
        const auto indexes = RenderStaticData::quadTriangleIndices();
        tileIndexBuffer.emplace(createBuffer(indexes.data(),
                                             indexes.bytes(),
                                             gfx::BufferUsageType::StaticDraw,
                                             /*isIndexBuffer=*/true,
                                             /*persistent=*/true));
    }
    return *tileIndexBuffer;
}

const UniqueVertexBufferResource& Context::getEmptyVertexBuffer() {
    if (!emptyVertexBuffer) {
        // This buffer is bound to vertex attribute indexes when the uniforms are used instead and
        // shaders are expected not to access the attribute values, but Metal requires a binding.
        // This buffer could also hold a single default value applied for all vertices, in which case
        // it could not be shared (See `MTL::VertexStepFunctionConstant` in the vertex attribute
        // descriptors, but that isn't currently being used.
        constexpr std::size_t size = 32;
        constexpr auto usage = gfx::BufferUsageType::StaticDraw;
        emptyVertexBuffer = std::make_unique<VertexBufferResource>(
            createBuffer(nullptr, size, usage, /*isIndexBuffer=*/false, /*persistent=*/false));
    }
    return emptyVertexBuffer;
}

namespace {
const auto clipMaskStencilMode = gfx::StencilMode{
    .test = gfx::StencilMode::Always(),
    .ref = 0,
    .mask = 0b11111111,
    .fail = gfx::StencilOpType::Keep,
    .depthFail = gfx::StencilOpType::Keep,
    .pass = gfx::StencilOpType::Replace,
};
const auto clipMaskDepthMode = gfx::DepthMode{
    .func = gfx::DepthFunctionType::Always, .mask = gfx::DepthMaskType::ReadOnly, .range = {0.0f, 1.0f}};
} // namespace

bool Context::renderTileClippingMasks(gfx::RenderPass& renderPass,
                                      RenderStaticData& staticData,
                                      const std::vector<shaders::ClipUBO>& tileUBOs) {
    using ShaderClass = shaders::ShaderSource<shaders::BuiltIn::ClippingMaskProgram, gfx::Backend::Type::Metal>;

    if (!clipMaskShader) {
        const auto group = staticData.shaders->getShaderGroup("ClippingMaskProgram");
        if (group) {
            clipMaskShader = std::static_pointer_cast<gfx::ShaderProgramBase>(group->getOrCreateShader(*this, {}));
        }
    }
    if (!clipMaskShader) {
        assert(!"Failed to create shader for clip masking");
        return false;
    }

    const auto& mtlShader = static_cast<const mtl::ShaderProgram&>(*clipMaskShader);
    auto& mtlRenderPass = static_cast<mtl::RenderPass&>(renderPass);
    const auto& encoder = mtlRenderPass.getMetalEncoder();
    const auto colorMode = gfx::ColorMode::disabled();

    // Create a vertex buffer from the fixed tile coordinates
    constexpr auto vertexSize = sizeof(gfx::Vertex<PositionOnlyLayoutAttributes>::a1);
    const auto& vertexRes = getTileVertexBuffer();
    if (!vertexRes) {
        assert(vertexSize == vertexRes.getSizeInBytes());
        return false;
    }

    // Create a buffer from the fixed tile indexes
    constexpr NS::UInteger indexCount = 6;
    const auto indexRes = &getTileIndexBuffer();
    if (!indexRes) {
        return false;
    }

    const auto& renderPassDescriptor = mtlRenderPass.getDescriptor();
    const auto& renderable = renderPassDescriptor.renderable;
    if (stencilStateRenderable != &renderable) {
        // We're on a new renderable, invalidate objects constructed for the previous one.
        clipMaskPipelineState.reset();
        clipMaskDepthStencilState.reset();
        stencilStateRenderable = &renderable;
    }

    // Create the depth-stencil state, if necessary.
    if (!clipMaskDepthStencilState) {
        if (auto depthStencilState = makeDepthStencilState(clipMaskDepthMode, clipMaskStencilMode, renderable)) {
            clipMaskDepthStencilState = std::move(depthStencilState);
        }
    }
    assert(clipMaskDepthStencilState || !"Failed to create depth-stencil state for clip masking");
    mtlRenderPass.setDepthStencilState(clipMaskDepthStencilState);

    if (!clipMaskPipelineState) {
        // A vertex descriptor tells Metal what's in the vertex buffer
        auto vertDesc = NS::RetainPtr(MTL::VertexDescriptor::vertexDescriptor());
        if (!vertDesc) {
            return false;
        }

        const auto& attribDesc = vertDesc->attributes()->object(ShaderClass::attributes[0].index);
        attribDesc->setBufferIndex(ShaderClass::attributes[0].bufferIndex);
        attribDesc->setOffset(0);
        attribDesc->setFormat(MTL::VertexFormatShort2);

        const auto& layoutDesc = vertDesc->layouts()->object(ShaderClass::attributes[0].bufferIndex);
        layoutDesc->setStride(static_cast<NS::UInteger>(vertexSize));
        layoutDesc->setStepFunction(MTL::VertexStepFunctionPerVertex);
        layoutDesc->setStepRate(1);

        // Create a render pipeline state, telling Metal how to render the primitives
        const std::size_t hash = mln::util::hash(ShaderClass::attributes[0].index,
                                                 0,
                                                 MTL::VertexFormatShort2,
                                                 vertexSize,
                                                 MTL::VertexStepFunctionPerVertex,
                                                 1);
        if (auto state = mtlShader.getRenderPipelineState(
                renderable, vertDesc, colorMode, mln::util::hash(colorMode.hash(), hash))) {
            clipMaskPipelineState = std::move(state);
        }
    }
    if (clipMaskPipelineState) {
        mtlRenderPass.setRenderPipelineState(clipMaskPipelineState);
    } else {
        assert(mtlShader.isWaitingOnCompile() || !"Failed to create render pipeline state for clip masking");
        return false;
    }

    // Create a buffer for the UBO data.
    constexpr auto uboSize = sizeof(shaders::ClipUBO);
    const auto bufferSize = tileUBOs.size() * uboSize;

    std::optional<BufferResource> tempBuffer;
    auto& uboBuffer = clipMaskUniformsBufferUsed ? tempBuffer : clipMaskUniformsBuffer;
    clipMaskUniformsBufferUsed = true;
    if (!uboBuffer || !*uboBuffer || uboBuffer->getSizeInBytes() < bufferSize) {
        uboBuffer = createBuffer(tileUBOs.data(),
                                 bufferSize,
                                 gfx::BufferUsageType::StaticDraw,
                                 /*isIndexBuffer=*/false,
                                 /*persistent=*/!clipMaskUniformsBufferUsed);
        if (!uboBuffer) {
            return false;
        }
    } else {
        uboBuffer->update(tileUBOs.data(), bufferSize, /*offset=*/0);
    }

    mtlRenderPass.setCullMode(MTL::CullModeNone);

    mtlRenderPass.bindVertex(vertexRes, /*offset=*/0, ShaderClass::attributes[0].bufferIndex);

    // The pass knows a buffer by its address, and each temporary one here has the same.
    mtlRenderPass.unbindVertex(shaders::idClippingMaskUBO);

    // Instancing is disabled for now because the `[[stencil]]` attribute in the fragment shader output
    // that we need to apply a different stencil value for each tile causes a problem on some older (A8-A11)
    // devices, specifically `XPC_ERROR_CONNECTION_INTERRUPTED` when creating a render pipeline state.
    // Adding a `[[depth(...)]]` output to the shader prevents this error, but the stencil value is
    // still not written to the stencil attachment on those same devices.
#if STENCIL_INSTANCING
    encoder->setVertexBuffer(uboBuffer.getMetalBuffer().get(), /*offset=*/0, shaders::idClippingMaskUBO);
    encoder->drawIndexedPrimitives(MTL::PrimitiveType::PrimitiveTypeTriangle,
                                   indexCount,
                                   MTL::IndexType::IndexTypeUInt16,
                                   indexRes->getMetalBuffer().get(),
                                   /*indexOffset=*/0,
                                   /*instanceCount=*/static_cast<NS::UInteger>(tileUBOs.size()));
#else
    for (std::size_t ii = 0; ii < tileUBOs.size(); ++ii) {
        // Through the render pass so its cached reference value stays in step with the encoder;
        // writing the encoder directly left the cache stale, and the next drawable whose
        // reference equalled the stale value was drawn against the last mask's ID instead.
        mtlRenderPass.setStencilReference(static_cast<int32_t>(tileUBOs[ii].stencil_ref));
        mtlRenderPass.bindVertex(*uboBuffer, /*offset=*/ii * uboSize, shaders::idClippingMaskUBO, /*size=*/uboSize);
        encoder->drawIndexedPrimitives(MTL::PrimitiveType::PrimitiveTypeTriangle,
                                       indexCount,
                                       MTL::IndexType::IndexTypeUInt16,
                                       indexRes->getMetalBuffer().get(),
                                       /*indexOffset=*/0,
                                       /*instanceCount=*/1);
    }
#endif

    stats.numDrawCalls++;
    stats.totalDrawCalls++;
    return true;
}

void Context::setDirtyState() {}

std::unique_ptr<gfx::OffscreenTexture> Context::createOffscreenTexture(Size size,
                                                                       gfx::TextureChannelDataType type,
                                                                       bool depth,
                                                                       bool stencil) {
    return std::make_unique<OffscreenTexture>(*this, size, type, depth, stencil);
}

std::unique_ptr<gfx::OffscreenTexture> Context::createOffscreenTexture(Size size, gfx::TextureChannelDataType type) {
    return createOffscreenTexture(size, type, /*depth=*/true, /*stencil=*/false);
}

std::unique_ptr<gfx::RenderbufferResource> Context::createRenderbufferResource(gfx::RenderbufferPixelType, Size) {
    return std::make_unique<RenderbufferResource>();
}

std::unique_ptr<gfx::DrawScopeResource> Context::createDrawScopeResource() {
    assert(false);
    return nullptr;
}

gfx::VertexAttributeArrayPtr Context::createVertexAttributeArray() const {
    return std::make_shared<VertexAttributeArray>();
}

#if !defined(NDEBUG)
void Context::visualizeStencilBuffer() {}

void Context::visualizeDepthBuffer(float) {}
#endif // !defined(NDEBUG)

void Context::clearStencilBuffer(int32_t) {
    // See `PaintParameters::clearStencil`
    assert(false);
}

namespace {

MTL::CompareFunction mapFunc(const gfx::DepthFunctionType func) {
    switch (func) {
        default:
        case gfx::DepthFunctionType::Never:
            return MTL::CompareFunction::CompareFunctionNever;
        case gfx::DepthFunctionType::Less:
            return MTL::CompareFunction::CompareFunctionLess;
        case gfx::DepthFunctionType::Equal:
            return MTL::CompareFunction::CompareFunctionEqual;
        case gfx::DepthFunctionType::LessEqual:
            return MTL::CompareFunction::CompareFunctionLessEqual;
        case gfx::DepthFunctionType::Greater:
            return MTL::CompareFunction::CompareFunctionGreater;
        case gfx::DepthFunctionType::NotEqual:
            return MTL::CompareFunction::CompareFunctionNotEqual;
        case gfx::DepthFunctionType::GreaterEqual:
            return MTL::CompareFunction::CompareFunctionGreaterEqual;
        case gfx::DepthFunctionType::Always:
            return MTL::CompareFunction::CompareFunctionAlways;
    };
}
MTL::CompareFunction mapFunc(const gfx::StencilFunctionType func) {
    switch (func) {
        default:
        case gfx::StencilFunctionType::Never:
            return MTL::CompareFunction::CompareFunctionNever;
        case gfx::StencilFunctionType::Less:
            return MTL::CompareFunction::CompareFunctionLess;
        case gfx::StencilFunctionType::Equal:
            return MTL::CompareFunction::CompareFunctionEqual;
        case gfx::StencilFunctionType::LessEqual:
            return MTL::CompareFunction::CompareFunctionLessEqual;
        case gfx::StencilFunctionType::Greater:
            return MTL::CompareFunction::CompareFunctionGreater;
        case gfx::StencilFunctionType::NotEqual:
            return MTL::CompareFunction::CompareFunctionNotEqual;
        case gfx::StencilFunctionType::GreaterEqual:
            return MTL::CompareFunction::CompareFunctionGreaterEqual;
        case gfx::StencilFunctionType::Always:
            return MTL::CompareFunction::CompareFunctionAlways;
    };
}

MTL::StencilOperation mapOperation(const gfx::StencilOpType op) {
    switch (op) {
        case gfx::StencilOpType::Zero:
            return MTL::StencilOperation::StencilOperationZero;
        default:
        case gfx::StencilOpType::Keep:
            return MTL::StencilOperation::StencilOperationKeep;
        case gfx::StencilOpType::Replace:
            return MTL::StencilOperation::StencilOperationReplace;
        case gfx::StencilOpType::Increment:
            return MTL::StencilOperation::StencilOperationIncrementClamp;
        case gfx::StencilOpType::Decrement:
            return MTL::StencilOperation::StencilOperationDecrementClamp;
        case gfx::StencilOpType::Invert:
            return MTL::StencilOperation::StencilOperationInvert;
        case gfx::StencilOpType::IncrementWrap:
            return MTL::StencilOperation::StencilOperationIncrementWrap;
        case gfx::StencilOpType::DecrementWrap:
            return MTL::StencilOperation::StencilOperationDecrementWrap;
    }
}

void applyDepthMode(const gfx::DepthMode& depthMode, MTL::DepthStencilDescriptor* desc) {
    desc->setDepthCompareFunction(mapFunc(depthMode.func));
    desc->setDepthWriteEnabled(depthMode.mask == gfx::DepthMaskType::ReadWrite);
    // depthMode.range ?
}

struct StencilModeVisitor {
    MTL::StencilDescriptor* desc;

    template <gfx::StencilFunctionType F>
    void operator()(const gfx::StencilMode::SimpleTest<F>& mode) {
        apply(mode.func, std::numeric_limits<uint32_t>::max());
    }
    template <gfx::StencilFunctionType F>
    void operator()(const gfx::StencilMode::MaskedTest<F>& mode) {
        apply(mode.func, mode.mask);
    }

    void apply(gfx::StencilFunctionType func, uint32_t mask) {
        desc->setStencilCompareFunction(mapFunc(func));
        desc->setReadMask(mask);
        desc->setWriteMask(mask);
    }
};

/// The stencil test's function and mask, as `StencilModeVisitor` sets them.
struct StencilTestVisitor {
    template <gfx::StencilFunctionType F>
    std::pair<gfx::StencilFunctionType, uint32_t> operator()(const gfx::StencilMode::SimpleTest<F>& mode) {
        return {mode.func, std::numeric_limits<uint32_t>::max()};
    }
    template <gfx::StencilFunctionType F>
    std::pair<gfx::StencilFunctionType, uint32_t> operator()(const gfx::StencilMode::MaskedTest<F>& mode) {
        return {mode.func, mode.mask};
    }
};

// helper type for the visitor #4
void applyStencilMode(const gfx::StencilMode& stencilMode, MTL::StencilDescriptor* desc) {
    mapbox::util::apply_visitor(StencilModeVisitor{desc}, stencilMode.test);

    desc->setStencilFailureOperation(mapOperation(stencilMode.fail));
    desc->setDepthFailureOperation(mapOperation(stencilMode.depthFail));
    desc->setDepthStencilPassOperation(mapOperation(stencilMode.pass));
}

} // namespace

MTLDepthStencilStatePtr Context::makeDepthStencilState(const gfx::DepthMode& depthMode,
                                                       const gfx::StencilMode& stencilMode,
                                                       const gfx::Renderable& renderable) const {
    // Setting depth/stencil properties when the corresponding target textures aren't set causes, e.g.:
    // `Draw Errors Validation MTLDepthStencilDescriptor sets depth test but MTLRenderPassDescriptor has a nil
    // depthAttachment texture`
    bool depth = false;
    bool stencil = false;
    const auto& renderableResource = renderable.getResource<RenderableResource>();
    if (const auto& rpd = renderableResource.getRenderPassDescriptor()) {
        depth = rpd->depthAttachment() && rpd->depthAttachment()->texture();
        stencil = rpd->stencilAttachment() && rpd->stencilAttachment()->texture();
    }

    // 298 the key comes from the modes, so a state already made costs no descriptor
    const auto key = depthStencilKey(depthMode, stencilMode, depth, stencil);
    if (const auto found = depthStencilStates.find(key); found != depthStencilStates.end()) {
        return found->second;
    }

    auto depthStencilDescriptor = NS::TransferPtr(MTL::DepthStencilDescriptor::alloc()->init());
    if (!depthStencilDescriptor) {
        return {};
    }
    if (depth) {
        applyDepthMode(depthMode, depthStencilDescriptor.get());
    }
    if (stencil) {
        auto stencilDescriptor = NS::TransferPtr(MTL::StencilDescriptor::alloc()->init());
        if (!stencilDescriptor) {
            return {};
        }
        applyStencilMode(stencilMode, stencilDescriptor.get());
        depthStencilDescriptor->setFrontFaceStencil(stencilDescriptor.get());
        depthStencilDescriptor->setBackFaceStencil(stencilDescriptor.get());
    }

    auto state = NS::TransferPtr(backend.getDevice()->newDepthStencilState(depthStencilDescriptor.get()));
    if (state) {
        depthStencilStates.emplace(key, state);
    }
    return state;
}

uint64_t depthStencilKey(const gfx::DepthMode& depthMode,
                         const gfx::StencilMode& stencilMode,
                         bool depth,
                         bool stencil) {
    uint64_t key = 0;
    if (depth) {
        key |= 1ULL | (uint64_t(mapFunc(depthMode.func)) << 1) |
               (uint64_t(depthMode.mask == gfx::DepthMaskType::ReadWrite) << 5);
    }
    if (stencil) {
        const auto [func, mask] = mapbox::util::apply_visitor(StencilTestVisitor{}, stencilMode.test);
        key |= (1ULL << 6) | (uint64_t(mapFunc(func)) << 7) | (uint64_t(mapOperation(stencilMode.fail)) << 11) |
               (uint64_t(mapOperation(stencilMode.depthFail)) << 15) |
               (uint64_t(mapOperation(stencilMode.pass)) << 19) | (uint64_t(mask) << 23);
    }
    return key;
}

void Context::bindGlobalUniformBuffers(gfx::RenderPass& renderPass) const noexcept {
    auto& mtlRenderPass = static_cast<mtl::RenderPass&>(renderPass);
    globalUniformBuffers.bindMtl(mtlRenderPass);
}

} // namespace mtl
} // namespace mln
