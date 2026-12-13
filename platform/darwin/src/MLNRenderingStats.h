#import <Foundation/Foundation.h>
#import "MLNFoundation.h"

NS_ASSUME_NONNULL_BEGIN

MLN_EXPORT
@interface MLNOverscaledTileID : NSObject
@property (readonly, nonatomic) int tileX;
@property (readonly, nonatomic) int tileY;
@property (readonly, nonatomic) int tileZ;
@property (readonly, nonatomic) int overscaledZ;
@property (readonly, nonatomic) int wrap;
@end

MLN_EXPORT
@interface MLNSourceLayerID : NSObject <NSCopying>
@property (readonly, nonatomic) NSString *sourceID;
@property (readonly, nonatomic) NSString *layerID;
@end

MLN_EXPORT
@interface MLNFeatureInfo : NSObject
@property (readonly, nonatomic) NSString *featureID;
/// The bounding box for this feature in NDC coordinates
/// NDC positive is up/right
@property (readonly, nonatomic) CGRect ndcBound;
@property (readonly, nonatomic) NSSet<MLNOverscaledTileID *> *tileIDs;
/// Source properties captured with this feature. Empty when property capture is disabled.
@property (readonly, nonatomic) NSDictionary<NSString *, id> *properties;
@end

MLN_EXPORT
@interface MLNRenderingStats : NSObject

/// Frame CPU encoding time (seconds)
@property (readonly, nonatomic) double encodingTime;
/// Frame CPU rendering time (seconds)
@property (readonly, nonatomic) double renderingTime;
/// Seconds the frame was blocked acquiring a drawable, included in `encodingTime` (Metal only)
@property (readonly, nonatomic) double drawableWaitTime;
/// The GPU's start to end on the last frame it finished, in seconds (Metal only)
@property (readonly, nonatomic) double gpuTime;

/// Number of frames rendered
@property (readonly, nonatomic) int numFrames;
/// Number of draw calls (`glDrawElements`, `drawIndexedPrimitives`, etc.) executed during the most
/// recent frame
@property (readonly, nonatomic) int numDrawCalls;
/// Total number of draw calls executed during all the frames
@property (readonly, nonatomic) int totalDrawCalls;

/// Total number of textures created
@property (readonly, nonatomic) int numCreatedTextures;
/// Net textures
@property (readonly, nonatomic) int numActiveTextures;
/// Net texture bindings
@property (readonly, nonatomic) int numTextureBindings;
/// Number of times a texture was updated
@property (readonly, nonatomic) int numTextureUpdates;
/// Number of bytes used in texture updates
@property (readonly, nonatomic) unsigned long textureUpdateBytes;

/// Number of buffers created
@property (readonly, nonatomic) unsigned long totalBuffers;
/// Number of SDK-specific buffers created
@property (readonly, nonatomic) unsigned long totalBufferObjs;
/// Number of times a buffer is updated
@property (readonly, nonatomic) unsigned long bufferUpdates;
/// Number of times an SDK-specific buffer is updated
@property (readonly, nonatomic) unsigned long bufferObjUpdates;
/// Sum of update sizes
@property (readonly, nonatomic) unsigned long bufferUpdateBytes;

/// Number of active buffers
@property (readonly, nonatomic) int numBuffers;
/// Number of active offscreen frame buffers
@property (readonly, nonatomic) int numFrameBuffers;

/// Number of active index buffers
@property (readonly, nonatomic) int numIndexBuffers;
/// Sum of index buffers update sizes
@property (readonly, nonatomic) unsigned long indexUpdateBytes;

/// Number of active vertex buffers
@property (readonly, nonatomic) int numVertexBuffers;
/// Sum of vertex buffers update sizes
@property (readonly, nonatomic) unsigned long vertexUpdateBytes;

/// Number of active uniform buffers
@property (readonly, nonatomic) int numUniformBuffers;
/// Number of times a uniform buffer is updated
@property (readonly, nonatomic) int numUniformUpdates;
/// Sum of uniform buffers update sizes
@property (readonly, nonatomic) unsigned long uniformUpdateBytes;

/// Total texture memory
@property (readonly, nonatomic) int memTextures;
/// Of that, what raster layers' tile textures hold
@property (readonly, nonatomic) long long memRasterTextures;
/// Total buffer memory
@property (readonly, nonatomic) int memBuffers;
/// Total index buffer memory
@property (readonly, nonatomic) int memIndexBuffers;
/// Total vertex buffer memory
@property (readonly, nonatomic) int memVertexBuffers;
/// Total uniform buffer memory
@property (readonly, nonatomic) int memUniformBuffers;

/// Number of stencil buffer clears
@property (readonly, nonatomic) int stencilClears;
/// Number of stencil buffer updates
@property (readonly, nonatomic) int stencilUpdates;

/// Terrain drape targets re-rendered, total over all the frames
@property (readonly, nonatomic) int numDrapeTargetsRendered;
/// Of those, the drapes never painted before, a total
@property (readonly, nonatomic) int numDrapeRepaintsNew;
/// Of those, the drapes re-rendered as the camera crossed an integer zoom, a total
@property (readonly, nonatomic) int numDrapeRepaintsForZoom;
/// Of those, the drapes re-rendered as they turned far or near, a total
@property (readonly, nonatomic) int numDrapeRepaintsForFar;
/// Of those, the drapes re-rendered as a draped layer's style changed, a total
@property (readonly, nonatomic) int numDrapeRepaintsForRevision;
/// Of those, the drapes re-rendered as the tiles under them changed, a total
@property (readonly, nonatomic) int numDrapeRepaintsForTiles;
/// Of those, the drapes re-rendered as the same tiles got new data, a total
@property (readonly, nonatomic) int numDrapeRepaintsForData;
/// Of those, the drapes re-rendered as a layer gained content or finer tiles under them, a total
@property (readonly, nonatomic) int numDrapeRepaintsForUpgrade;
/// Terrain drape targets made, total over all the frames
@property (readonly, nonatomic) int numDrapeTargetsMade;
/// Terrain drape targets freed as their tile left the cover or changed size, a total
@property (readonly, nonatomic) int numDrapeTargetsFreed;
/// Terrain drape targets remade because their tile's size on screen changed, a total
@property (readonly, nonatomic) int numDrapeTargetsResized;
/// Texels of the terrain drape targets re-rendered, total over all the frames
@property (readonly, nonatomic) int64_t drapeTexelsRendered;
/// Hillshade prepare passes drawn, one DEM tile each, total over all the frames
@property (readonly, nonatomic) int numHillshadePrepares;
/// Terrain mesh vertices the surface and depth passes drew, total over all the frames
@property (readonly, nonatomic) int64_t numTerrainVertices;

/// Terrain drape targets whose re-render the per-frame load budget deferred, total over all
/// the frames. Each deferral asks for a follow-up frame.
@property (readonly, nonatomic) int numDrapeTargetsDeferred;
/// New tile builds the load budget deferred, total over all the frames and counted once per
/// tile per frame. Each deferral asks for a follow-up frame.
@property (readonly, nonatomic) int numNewTileBuildsDeferred;
/// Follow-up frames asked for an empty terrain drape cover, total over all the frames. The
/// retry is bounded, so at most 4 per empty stretch.
@property (readonly, nonatomic) int numTerrainCoverPendingFrames;

/* Collected feature information by layer, if enabled via MLNMapView.captureRenderedFeatureInfo
    (MLNSourceLayerID -> [MLNFeatureInfo])
 */
@property (readonly, nonatomic) NSDictionary *frameRenderedFeatures;

@end

NS_ASSUME_NONNULL_END
