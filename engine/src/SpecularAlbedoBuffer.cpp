// THE SPECULAR LOBE'S ALBEDO TABLE ON THE GPU (SpecularAlbedoBuffer.h has the design).
#include "SpecularAlbedoBuffer.h"

#include "SpecularAlbedo.h"

#include "Vao/OgreConstBufferPacked.h"
#include "Vao/OgreVaoManager.h"

namespace Ogre
{
    namespace
    {
        VaoManager *gVaoManager = nullptr;          // render thread only
        ConstBufferPacked *gBuffer = nullptr;       // render thread only
    }  // namespace

    namespace SpecularAlbedo
    {
        ConstBufferPacked *constBuffer( VaoManager *vaoManager )
        {
            if( !vaoManager )
                return nullptr;
            if( gBuffer && gVaoManager != vaoManager )
                releaseConstBuffer();
            if( !gBuffer )
            {
                // AS THE SHADER DECLARES IT: float4 jahSpecularAlbedoTable[528] (std140 packs a
                // float4 array tight, so the bytes are the table's).
                static_assert( kFloats == 528u * 4u, "the shader's array is 528 float4s" );
                gBuffer = vaoManager->createConstBuffer( sizeof( kTable ), BT_IMMUTABLE,
                                                         const_cast<float *>( kTable ), false );
                gVaoManager = vaoManager;
            }
            return gBuffer;
        }

        ConstBufferPacked *constBufferIfCreated() { return gBuffer; }

        void releaseConstBuffer()
        {
            if( gBuffer && gVaoManager )
                gVaoManager->destroyConstBuffer( gBuffer );
            gBuffer = nullptr;
            gVaoManager = nullptr;
        }
    }  // namespace SpecularAlbedo
}  // namespace Ogre
