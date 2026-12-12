/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company. 

This file is part of the Doom 3 BFG Edition GPL Source Code ("Doom 3 BFG Edition Source Code").  

Doom 3 BFG Edition Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 BFG Edition Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 BFG Edition Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 BFG Edition Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 BFG Edition Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

#pragma hdrstop
#include "../../idlib/precompiled.h"


#include "../Game_local.h"

#if defined( ID_PS2 )
#include "ps2/game/anim_format.h"
#include "ps2/system/heap.h"
#include "ps2/system/streamed_file.h"
#endif

idCVar binaryLoadAnim( "binaryLoadAnim", "1", 0, "enable binary load/write of idMD5Anim" );

#if defined( ID_PS2 )
// [PS2_D3BFG]: the frames a map's animations may keep loaded; the oldest used unload past it.
idCVar ps2_animCache( "ps2_animCache", "2048", CVAR_GAME | CVAR_INTEGER, "KB of md5 animation frames kept loaded", 0, 65536 );

// [PS2_D3BFG]: whether an animation reads a cooked .d3an beside its generated file. Off until the map
// cook writes them into the containers: a miss looks through the loose directories, a drive call.
idCVar ps2_cookedAnims( "ps2_cookedAnims", "0", CVAR_GAME | CVAR_BOOL, "read an animation's cooked .d3an beside its generated file" );

// A header is read through a window this size: most of mars_city1's are smaller.
static const int ANIM_HEADER_WINDOW_BYTES = 8 * 1024;

idMD5Anim *	idMD5Anim::cacheNewest = NULL;
idMD5Anim *	idMD5Anim::cacheOldest = NULL;
int			idMD5Anim::cacheBytes = 0;
int			idMD5Anim::cacheLoads = 0;
int			idMD5Anim::cacheUnloads = 0;
#endif

static const byte B_ANIM_MD5_VERSION = 101;
static const unsigned int B_ANIM_MD5_MAGIC = ( 'B' << 24 ) | ( 'M' << 16 ) | ( 'D' << 8 ) | B_ANIM_MD5_VERSION;

static const int JOINT_FRAME_PAD	= 1;	// one extra to be able to read one more float than is necessary

bool idAnimManager::forceExport = false;

/***********************************************************************

	idMD5Anim

***********************************************************************/

/*
====================
idMD5Anim::idMD5Anim
====================
*/
idMD5Anim::idMD5Anim() {
	ref_count	= 0;
	numFrames	= 0;
	numJoints	= 0;
	frameRate	= 24;
	animLength	= 0;
	numAnimatedComponents = 0;
	totaldelta.Zero();
#if defined( ID_PS2 )
	boundsOffset	= -1;
	framesOffset	= -1;
	numFileBounds	= 0;
	numFileFloats	= 0;
	deltaRead		= true;
	cacheNewer		= NULL;
	cacheOlder		= NULL;
	cooked			= NULL;
	packedFrames	= NULL;
#endif
}

/*
====================
idMD5Anim::idMD5Anim
====================
*/
idMD5Anim::~idMD5Anim() {
	Free();
}

/*
====================
idMD5Anim::Free
====================
*/
void idMD5Anim::Free() {
#if defined( ID_PS2 )
	// [PS2_D3BFG]: loaded frames leave the cache first.
	if ( boundsOffset >= 0 && ( componentFrames.Num() != 0 || packedFrames != NULL ) ) {
		UnloadFrames();
	}
	if ( cooked != NULL ) {
		Mem_Free16( cooked );
		cooked = NULL;
	}
	boundsOffset	= -1;
	framesOffset	= -1;
	numFileBounds	= 0;
	numFileFloats	= 0;
	deltaRead		= true;
#endif
	numFrames	= 0;
	numJoints	= 0;
	frameRate	= 24;
	animLength	= 0;
	numAnimatedComponents = 0;
	//name		= "";

	totaldelta.Zero();

	jointInfo.Clear();
	bounds.Clear();
	componentFrames.Clear();
}

/*
====================
idMD5Anim::NumFrames
====================
*/
int	idMD5Anim::NumFrames() const {
	return numFrames;
}

/*
====================
idMD5Anim::NumJoints
====================
*/
int	idMD5Anim::NumJoints() const {
	return numJoints;
}

/*
====================
idMD5Anim::Length
====================
*/
int idMD5Anim::Length() const {
	return animLength;
}

/*
=====================
idMD5Anim::TotalMovementDelta
=====================
*/
const idVec3 &idMD5Anim::TotalMovementDelta() const {
#if defined( ID_PS2 )
	// [PS2_D3BFG]: the delta follows the frames in the file, read with them or alone.
	if ( !deltaRead ) {
		const_cast< idMD5Anim * >( this )->ReadDelta();
	}
#endif
	return totaldelta;
}

/*
=====================
idMD5Anim::TotalMovementDelta
=====================
*/
const char *idMD5Anim::Name() const {
	return name;
}

/*
====================
idMD5Anim::Reload
====================
*/
bool idMD5Anim::Reload() {
	idStr filename;

	filename = name;
	Free();

	return LoadAnim( filename );
}

/*
====================
idMD5Anim::Allocated
====================
*/
size_t idMD5Anim::Allocated() const {
	size_t	size = bounds.Allocated() + jointInfo.Allocated() + componentFrames.Allocated() + name.Allocated();
#if defined( ID_PS2 )
	if ( packedFrames != NULL ) {	// [PS2_D3BFG]: a cooked anim's packed frames
		size += cooked->fileBytes - cooked->headBytes;
	}
#endif
	return size;
}

/*
====================
idMD5Anim::LoadAnim
====================
*/
bool idMD5Anim::LoadAnim( const char * filename ) {

	idLexer	parser( LEXFL_ALLOWPATHNAMES | LEXFL_NOSTRINGESCAPECHARS | LEXFL_NOSTRINGCONCAT );
	idToken	token;

	idStr generatedFileName = "generated/anim/";
	generatedFileName.AppendPath( filename );
	generatedFileName.SetFileExtension( ".bMD5anim" );

	// Get the timestamp on the original file, if it's newer than what is stored in binary model, regenerate it
	ID_TIME_T sourceTimeStamp = fileSystem->GetTimestamp( filename );

#if defined( ID_PS2 )
	// [PS2_D3BFG]: a cooked anim's head (.d3an beside the binary file) or the binary file's header
	// alone; their frames are read on first use. A refused header leaves nothing behind for the next
	// read.
	if ( binaryLoadAnim.GetBool() ) {
		if ( ps2_cookedAnims.GetBool() ) {
			idStr cookedFileName = generatedFileName;
			cookedFileName.SetFileExtension( ".d3an" );
			if ( LoadCookedHeader( cookedFileName ) ) {
				name = filename;
				return true;
			}
			Free();
		}
		if ( LoadBinaryHeader( generatedFileName, sourceTimeStamp ) ) {
			name = filename;
			return true;
		}
		Free();
	}
#endif

	idFileLocal file( fileSystem->OpenFileReadMemory( generatedFileName ) );
	if ( binaryLoadAnim.GetBool() && LoadBinary( file, sourceTimeStamp ) ) {
		name = filename;
		if ( cvarSystem->GetCVarBool( "fs_buildresources" ) ) {
			// for resource gathering write this anim to the preload file for this map
			fileSystem->AddAnimPreload( name );
		}
		return true;
	}

	if ( !parser.LoadFile( filename ) ) {
		return false;
	}

#if defined( ID_PS2 )
	// [PS2_D3BFG]: The PS2 reads animations from their binary versions only (the retail data has no
	// text animation).
	common->Warning( "animation '%s' has no binary version", filename );
	return false;
#else

	name = filename;
	
	Free();

	parser.ExpectTokenString( MD5_VERSION_STRING );
	int version = parser.ParseInt();
	if ( version != MD5_VERSION ) {
		parser.Error( "Invalid version %d.  Should be version %d\n", version, MD5_VERSION );
	}

	// skip the commandline
	parser.ExpectTokenString( "commandline" );
	parser.ReadToken( &token );

	// parse num frames
	parser.ExpectTokenString( "numFrames" );
	numFrames = parser.ParseInt();
	if ( numFrames <= 0 ) {
		parser.Error( "Invalid number of frames: %d", numFrames );
	}

	// parse num joints
	parser.ExpectTokenString( "numJoints" );
	numJoints = parser.ParseInt();
	if ( numJoints <= 0 ) {
		parser.Error( "Invalid number of joints: %d", numJoints );
	}

	// parse frame rate
	parser.ExpectTokenString( "frameRate" );
	frameRate = parser.ParseInt();
	if ( frameRate < 0 ) {
		parser.Error( "Invalid frame rate: %d", frameRate );
	}

	// parse number of animated components
	parser.ExpectTokenString( "numAnimatedComponents" );
	numAnimatedComponents = parser.ParseInt();
	if ( ( numAnimatedComponents < 0 ) || ( numAnimatedComponents > numJoints * 6 ) ) {
		parser.Error( "Invalid number of animated components: %d", numAnimatedComponents );
	}

	// parse the hierarchy
	jointInfo.SetGranularity( 1 );
	jointInfo.SetNum( numJoints );
	parser.ExpectTokenString( "hierarchy" );
	parser.ExpectTokenString( "{" );
	for ( int i = 0; i < numJoints; i++ ) {
		parser.ReadToken( &token );
		jointInfo[ i ].nameIndex = animationLib.JointIndex( token );
		
		// parse parent num
		jointInfo[ i ].parentNum = parser.ParseInt();
		if ( jointInfo[ i ].parentNum >= i ) {
			parser.Error( "Invalid parent num: %d", jointInfo[ i ].parentNum );
		}

		if ( ( i != 0 ) && ( jointInfo[ i ].parentNum < 0 ) ) {
			parser.Error( "Animations may have only one root joint" );
		}

		// parse anim bits
		jointInfo[ i ].animBits = parser.ParseInt();
		if ( jointInfo[ i ].animBits & ~63 ) {
			parser.Error( "Invalid anim bits: %d", jointInfo[ i ].animBits );
		}

		// parse first component
		jointInfo[ i ].firstComponent = parser.ParseInt();
		if ( ( numAnimatedComponents > 0 ) && ( ( jointInfo[ i ].firstComponent < 0 ) || ( jointInfo[ i ].firstComponent >= numAnimatedComponents ) ) ) {
			parser.Error( "Invalid first component: %d", jointInfo[ i ].firstComponent );
		}
	}

	parser.ExpectTokenString( "}" );

	// parse bounds
	parser.ExpectTokenString( "bounds" );
	parser.ExpectTokenString( "{" );
	bounds.SetGranularity( 1 );
	bounds.SetNum( numFrames );
	for ( int i = 0; i < numFrames; i++ ) {
		parser.Parse1DMatrix( 3, bounds[ i ][ 0 ].ToFloatPtr() );
		parser.Parse1DMatrix( 3, bounds[ i ][ 1 ].ToFloatPtr() );
	}
	parser.ExpectTokenString( "}" );

	// parse base frame
	baseFrame.SetGranularity( 1 );
	baseFrame.SetNum( numJoints );
	parser.ExpectTokenString( "baseframe" );
	parser.ExpectTokenString( "{" );
	for ( int i = 0; i < numJoints; i++ ) {
		idCQuat q;
		parser.Parse1DMatrix( 3, baseFrame[ i ].t.ToFloatPtr() );
		parser.Parse1DMatrix( 3, q.ToFloatPtr() );//baseFrame[ i ].q.ToFloatPtr() );
		baseFrame[ i ].q = q.ToQuat();//.w = baseFrame[ i ].q.CalcW();
		baseFrame[ i ].w = 0.0f;
	}
	parser.ExpectTokenString( "}" );

	// parse frames
	componentFrames.SetGranularity( 1 );
	componentFrames.SetNum( numAnimatedComponents * numFrames + JOINT_FRAME_PAD );
	componentFrames[numAnimatedComponents * numFrames + JOINT_FRAME_PAD - 1] = 0.0f;

	float *componentPtr = componentFrames.Ptr();
	for ( int i = 0; i < numFrames; i++ ) {
		parser.ExpectTokenString( "frame" );
		int num = parser.ParseInt();
		if ( num != i ) {
			parser.Error( "Expected frame number %d", i );
		}
		parser.ExpectTokenString( "{" );
		
		for ( int j = 0; j < numAnimatedComponents; j++, componentPtr++ ) {
			*componentPtr = parser.ParseFloat();
		}

		parser.ExpectTokenString( "}" );
	}

	// get total move delta
	if ( !numAnimatedComponents ) {
		totaldelta.Zero();
	} else {
		componentPtr = &componentFrames[ jointInfo[ 0 ].firstComponent ];
		if ( jointInfo[ 0 ].animBits & ANIM_TX ) {
			for ( int i = 0; i < numFrames; i++ ) {
				componentPtr[ numAnimatedComponents * i ] -= baseFrame[ 0 ].t.x;
			}
			totaldelta.x = componentPtr[ numAnimatedComponents * ( numFrames - 1 ) ];
			componentPtr++;
		} else {
			totaldelta.x = 0.0f;
		}
		if ( jointInfo[ 0 ].animBits & ANIM_TY ) {
			for ( int i = 0; i < numFrames; i++ ) {
				componentPtr[ numAnimatedComponents * i ] -= baseFrame[ 0 ].t.y;
			}
			totaldelta.y = componentPtr[ numAnimatedComponents * ( numFrames - 1 ) ];
			componentPtr++;
		} else {
			totaldelta.y = 0.0f;
		}
		if ( jointInfo[ 0 ].animBits & ANIM_TZ ) {
			for ( int i = 0; i < numFrames; i++ ) {
				componentPtr[ numAnimatedComponents * i ] -= baseFrame[ 0 ].t.z;
			}
			totaldelta.z = componentPtr[ numAnimatedComponents * ( numFrames - 1 ) ];
		} else {
			totaldelta.z = 0.0f;
		}
	}
	baseFrame[ 0 ].t.Zero();

	// we don't count last frame because it would cause a 1 frame pause at the end
	animLength = ( ( numFrames - 1 ) * 1000 + frameRate - 1 ) / frameRate;

	if ( binaryLoadAnim.GetBool() ) {
		idLib::Printf( "Writing %s\n", generatedFileName.c_str() );
		idFileLocal outputFile( fileSystem->OpenFileWrite( generatedFileName, "fs_basepath" ) );
		WriteBinary( outputFile, sourceTimeStamp );
	}

	// done
	return true;
#endif
}

/*
========================
idMD5Anim::LoadBinary
========================
*/
bool idMD5Anim::LoadBinary( idFile * file, ID_TIME_T sourceTimeStamp ) {

	if ( file == NULL ) {
		return false;
	}

	unsigned int magic = 0;
	file->ReadBig( magic );
	if ( magic != B_ANIM_MD5_MAGIC ) {
		return false;
	}

	ID_TIME_T loadedTimeStamp;
	file->ReadBig( loadedTimeStamp );
	if ( !fileSystem->InProductionMode() && sourceTimeStamp != loadedTimeStamp ) {
		return false;
	}

	file->ReadBig( numFrames );
	file->ReadBig( frameRate );
	file->ReadBig( animLength );
	file->ReadBig( numJoints );
	file->ReadBig( numAnimatedComponents );

	int num;
	file->ReadBig( num );
	bounds.SetNum( num );
	for ( int i = 0; i < num; i++ ) {
		idBounds & b = bounds[i];
		file->ReadBig( b[0] );
		file->ReadBig( b[1] );
	}

	file->ReadBig( num );
	jointInfo.SetNum( num );
	for ( int i = 0; i < num; i++ ) {
		jointAnimInfo_t & j = jointInfo[i];

		idStr jointName;
		file->ReadString( jointName );
		if ( jointName.IsEmpty() ) {
			j.nameIndex = -1;
		} else {
			j.nameIndex = animationLib.JointIndex( jointName.c_str() );
		}

		file->ReadBig( j.parentNum );
		file->ReadBig( j.animBits );
		file->ReadBig( j.firstComponent );
	}

	file->ReadBig( num );
	baseFrame.SetNum( num );
	for ( int i = 0; i < num; i++ ) {
		idJointQuat & j = baseFrame[i];
		file->ReadBig( j.q.x );
		file->ReadBig( j.q.y );
		file->ReadBig( j.q.z );
		file->ReadBig( j.q.w );
		file->ReadVec3( j.t );
		j.w = 0.0f;
	}

	file->ReadBig( num );
	componentFrames.SetNum( num + JOINT_FRAME_PAD );
	for ( int i = 0; i < componentFrames.Num(); i++ ) {
		file->ReadFloat( componentFrames[i] );
	}

	//file->ReadString( name );
	file->ReadVec3( totaldelta );
	//file->ReadBig( ref_count );

	return true;
}

#if defined( ID_PS2 )
/*
========================
idMD5Anim::LoadBinaryHeader

[PS2_D3BFG]: LoadBinary without the frames: the header, the joints and the base frame are read
through a small window and the bounds skipped; the offsets of the bounds and the frames are kept
for ReadFrames. False for a file LoadBinary would refuse or one whose sizes disagree with its length.
========================
*/
bool idMD5Anim::LoadBinaryHeader( const char * generatedFileName, ID_TIME_T sourceTimeStamp ) {
	idFileLocal file( ps2::system::fs::OpenStreamed( generatedFileName, ANIM_HEADER_WINDOW_BYTES ) );
	if ( file == NULL ) {
		return false;
	}

	unsigned int magic = 0;
	file->ReadBig( magic );
	if ( magic != B_ANIM_MD5_MAGIC ) {
		return false;
	}

	ID_TIME_T loadedTimeStamp;
	file->ReadBig( loadedTimeStamp );
	if ( !fileSystem->InProductionMode() && sourceTimeStamp != loadedTimeStamp ) {
		return false;
	}

	file->ReadBig( numFrames );
	file->ReadBig( frameRate );
	file->ReadBig( animLength );
	file->ReadBig( numJoints );
	file->ReadBig( numAnimatedComponents );

	int num = -1;
	file->ReadBig( num );
	if ( num < numFrames || numFrames < 1 || num > file->Length() / (int)sizeof( idBounds ) ) {
		return false;
	}
	numFileBounds = num;
	boundsOffset = file->Tell();
	if ( file->Seek( numFileBounds * (int)sizeof( idBounds ), FS_SEEK_CUR ) != 0 ) {
		return false;
	}

	num = -1;
	file->ReadBig( num );
	if ( num < 0 || num > file->Length() / 16 ) {
		return false;
	}
	jointInfo.SetNum( num );
	for ( int i = 0; i < num; i++ ) {
		jointAnimInfo_t & j = jointInfo[i];

		idStr jointName;
		file->ReadString( jointName );
		if ( jointName.IsEmpty() ) {
			j.nameIndex = -1;
		} else {
			j.nameIndex = animationLib.JointIndex( jointName.c_str() );
		}

		file->ReadBig( j.parentNum );
		file->ReadBig( j.animBits );
		file->ReadBig( j.firstComponent );
	}

	num = -1;
	file->ReadBig( num );
	if ( num < 0 || num > file->Length() / 28 ) {
		return false;
	}
	baseFrame.SetNum( num );
	for ( int i = 0; i < num; i++ ) {
		idJointQuat & j = baseFrame[i];
		file->ReadBig( j.q.x );
		file->ReadBig( j.q.y );
		file->ReadBig( j.q.z );
		file->ReadBig( j.q.w );
		file->ReadVec3( j.t );
		j.w = 0.0f;
	}

	num = -1;
	file->ReadBig( num );
	framesOffset = file->Tell();
	const int remaining = file->Length() - framesOffset - (int)sizeof( idVec3 );
	if ( num < 0 || remaining < 0 || remaining / (int)sizeof( float ) != num + JOINT_FRAME_PAD ||
			remaining % (int)sizeof( float ) != 0 || numAnimatedComponents < 0 ||
			(int64)numAnimatedComponents * numFrames > num ) {
		return false;
	}
	numFileFloats = num + JOINT_FRAME_PAD;
	deltaRead = false;
	return true;
}

/*
========================
idMD5Anim::LoadCookedHeader

[PS2_D3BFG]: a cooked anim's head (ps2/game/anim_format.h), validated whole: the header, the joints,
the base frame and the movement delta go where LoadBinary puts them, and the decode tables (the joints'
and the channels' records) stay in one allocation. False, silently, when the file does not exist;
false with a warning for a head the validator refuses.
========================
*/
bool idMD5Anim::LoadCookedHeader( const char * cookedFileName ) {
	idFileLocal file( ps2::system::fs::OpenStreamed( cookedFileName, ANIM_HEADER_WINDOW_BYTES ) );
	if ( file == NULL ) {
		return false;
	}

	const int length = file->Length();
	byte header[ ps2::game::anim::kHeaderBytes ];
	if ( length < (int)sizeof( header ) || file->Read( header, sizeof( header ) ) != (int)sizeof( header ) ) {
		common->Warning( "cooked anim '%s' refused: truncated", cookedFileName );
		return false;
	}

	const int headBytes = header[48] | ( header[49] << 8 ) | ( header[50] << 16 ) | ( header[51] << 24 );
	if ( headBytes < (int)sizeof( header ) || headBytes > length ) {
		common->Warning( "cooked anim '%s' refused: bad head size", cookedFileName );
		return false;
	}

	byte * head = (byte *)Mem_Alloc16( headBytes, TAG_MD5_ANIM );
	memcpy( head, header, sizeof( header ) );
	ps2::game::anim::Head tables;
	const char * refused = file->Read( head + sizeof( header ), headBytes - (int)sizeof( header ) ) == headBytes - (int)sizeof( header )
		? ps2::game::anim::ValidateHead( head, headBytes, length, tables ) : "unreadable";
	if ( refused != NULL ) {
		common->Warning( "cooked anim '%s' refused: %s", cookedFileName, refused );
		Mem_Free16( head );
		return false;
	}

	numFrames = tables.frames;
	frameRate = tables.frameRate;
	animLength = tables.animLength;
	numJoints = tables.joints;
	numAnimatedComponents = tables.animatedComponents;
	totaldelta.Set( tables.delta[0], tables.delta[1], tables.delta[2] );

	jointInfo.SetNum( numJoints );
	baseFrame.SetNum( numJoints );
	for ( int i = 0; i < numJoints; i++ ) {
		const ps2::game::anim::JointRecord & record = tables.jointRecords[i];
		const char * jointName = tables.names + record.nameOffset;
		jointInfo[i].nameIndex = jointName[0] != '\0' ? animationLib.JointIndex( jointName ) : -1;
		jointInfo[i].parentNum = record.parent;
		jointInfo[i].animBits = record.animBits;
		jointInfo[i].firstComponent = record.firstComponent;

		const float * base = tables.baseFrame + 8 * i;
		baseFrame[i].q.Set( base[0], base[1], base[2], base[3] );
		baseFrame[i].t.Set( base[4], base[5], base[6] );
		baseFrame[i].w = 0.0f;
	}

	// The tables the samplers decode with, after a copy of the validated head's description.
	const int tablesOffset = ( (int)sizeof( ps2::game::anim::Head ) + 15 ) & ~15;
	const int jointBytes = numJoints * (int)sizeof( ps2::game::anim::JointRecord );
	const int channelBytes = (int)tables.channels * (int)sizeof( ps2::game::anim::ChannelRecord );
	byte * kept = (byte *)Mem_Alloc16( tablesOffset + jointBytes + channelBytes, TAG_MD5_ANIM );
	memcpy( kept + tablesOffset, tables.jointRecords, jointBytes );
	memcpy( kept + tablesOffset + jointBytes, tables.channelRecords, channelBytes );
	tables.jointRecords = (const ps2::game::anim::JointRecord *)( kept + tablesOffset );
	tables.channelRecords = (const ps2::game::anim::ChannelRecord *)( kept + tablesOffset + jointBytes );
	tables.baseFrame = NULL;
	tables.names = NULL;
	cooked = new ( kept ) ps2::game::anim::Head( tables );
	Mem_Free16( head );

	numFileBounds = numFrames;
	numFileFloats = 0;
	boundsOffset = (int)tables.headBytes;
	framesOffset = (int)tables.framesOffset;
	deltaRead = true;
	return true;
}

/*
========================
idMD5Anim::CookedFrame

[PS2_D3BFG]: a resident cooked anim's frame record.
========================
*/
const byte * idMD5Anim::CookedFrame( int frame ) const {
	return packedFrames + ps2::game::anim::BoundsBytes( cooked->frames ) + frame * (int)cooked->frameBytes;
}

/*
========================
idMD5Anim::DecodeCookedJoint

[PS2_D3BFG]: a joint of a resident cooked anim's frame: the base frame's, with what the frame animates.
========================
*/
void idMD5Anim::DecodeCookedJoint( int frame, int joint, idJointQuat & out ) const {
	out = baseFrame[ joint ];
	ps2::game::anim::DecodeJoint( *cooked, CookedFrame( frame ), joint, out.q.ToFloatPtr(), out.t.ToFloatPtr() );
}

/*
========================
idMD5Anim::GeneratedFileName
========================
*/
void idMD5Anim::GeneratedFileName( idStr & fileName ) const {
	fileName = "generated/anim/";
	fileName.AppendPath( name );
	fileName.SetFileExtension( ".bMD5anim" );
}

/*
========================
idMD5Anim::FrameBytes
========================
*/
int idMD5Anim::FrameBytes() const {
	if ( cooked != NULL ) {	// [PS2_D3BFG]: the packed tail and the bounds decoded from it
		return (int)( cooked->fileBytes - cooked->headBytes ) + numFileBounds * (int)sizeof( idBounds );
	}
	return numFileBounds * (int)sizeof( idBounds ) + numFileFloats * (int)sizeof( float );
}

/*
========================
idMD5Anim::UseFrames

[PS2_D3BFG]: makes the frames resident and the newest in the cache.
========================
*/
void idMD5Anim::UseFrames() const {
	if ( boundsOffset < 0 ) {
		return;
	}

	idMD5Anim * self = const_cast< idMD5Anim * >( this );
	if ( componentFrames.Num() == 0 && packedFrames == NULL ) {
		self->ReadFrames();
		return;
	}

	if ( cacheNewest == this ) {
		return;
	}

	// unlink, then relink at the newest end
	cacheNewer->cacheOlder = cacheOlder;
	if ( cacheOlder != NULL ) {
		cacheOlder->cacheNewer = cacheNewer;
	} else {
		cacheOldest = cacheNewer;
	}
	cacheOlder = cacheNewest;
	cacheNewer = NULL;
	cacheNewest->cacheNewer = self;
	cacheNewest = self;
}

/*
========================
idMD5Anim::ReadFrames

[PS2_D3BFG]: the bounds (stored big-endian) and the frames with the delta after them (little-endian,
as the EE) straight into their lists, after unloading the oldest frames past the cache's budget, and
while the heap has no block for them: the frames are elastic, so they give way before the last free
block runs out (a block of all of them, probed, stands for their two lists').
========================
*/
void idMD5Anim::ReadFrames() {
	const int bytes = FrameBytes();
	const int budget = ps2_animCache.GetInteger() * 1024;
	while ( cacheOldest != NULL && cacheBytes + bytes > budget ) {
		cacheOldest->UnloadFrames();
	}

	while ( cacheOldest != NULL ) {
		void * const probe = ps2::system::heap::TryAlloc( (size_t)bytes, TAG_MD5_ANIM, 16 );
		if ( probe != NULL ) {
			ps2::system::heap::Free( probe );
			break;
		}
		cacheOldest->UnloadFrames();
	}

	idStr fileName;
	GeneratedFileName( fileName );

	if ( cooked != NULL ) {
		// A cooked anim's tail whole: its bounds decoded, its frame records kept packed.
		const int tailBytes = (int)( cooked->fileBytes - cooked->headBytes );
		fileName.SetFileExtension( ".d3an" );
		packedFrames = (byte *)Mem_Alloc16( tailBytes, TAG_MD5_ANIM );
		if ( !fileSystem->ReadFileRange( fileName, boundsOffset, packedFrames, tailBytes ) ) {
			common->FatalError( "Couldn't read the frames of anim '%s'", name.c_str() );
		}
#if PS2_D3BFG_ASSERTS
		// The head bounds every offset the samplers read, so a damaged tail can only bend a pose:
		// assertion builds check it.
		if ( !ps2::game::anim::CheckTail( *cooked, packedFrames, tailBytes ) ) {
			common->FatalError( "The frames of cooked anim '%s' fail their checksum", name.c_str() );
		}
#endif
		bounds.SetNum( numFileBounds );
		for ( int i = 0; i < numFileBounds; i++ ) {
			ps2::game::anim::DecodeBounds( *cooked, packedFrames, i, bounds[i][0].ToFloatPtr(), bounds[i][1].ToFloatPtr() );
		}
	} else {
		bounds.SetNum( numFileBounds );
		componentFrames.SetNum( numFileFloats + 3 );
		const bool read = fileSystem->ReadFileRange( fileName, boundsOffset, bounds.Ptr(), numFileBounds * (int)sizeof( idBounds ) ) &&
			fileSystem->ReadFileRange( fileName, framesOffset, componentFrames.Ptr(), ( numFileFloats + 3 ) * (int)sizeof( float ) );
		if ( !read ) {
			common->FatalError( "Couldn't read the frames of anim '%s'", name.c_str() );
		}

		idSwap::BigArray( bounds[0].ToFloatPtr(), numFileBounds * 6 );
		if ( !deltaRead ) {
			const float * const delta = componentFrames.Ptr() + numFileFloats;
			totaldelta.Set( LittleFloat( delta[0] ), LittleFloat( delta[1] ), LittleFloat( delta[2] ) );
			deltaRead = true;
		}
		componentFrames.SetNum( numFileFloats );
	}

	cacheNewer = NULL;
	cacheOlder = cacheNewest;
	if ( cacheNewest != NULL ) {
		cacheNewest->cacheNewer = this;
	} else {
		cacheOldest = this;
	}
	cacheNewest = this;
	cacheBytes += bytes;
	cacheLoads++;
}

/*
========================
idMD5Anim::UnloadFrames
========================
*/
void idMD5Anim::UnloadFrames() {
	if ( cacheNewer != NULL ) {
		cacheNewer->cacheOlder = cacheOlder;
	} else {
		cacheNewest = cacheOlder;
	}
	if ( cacheOlder != NULL ) {
		cacheOlder->cacheNewer = cacheNewer;
	} else {
		cacheOldest = cacheNewer;
	}
	cacheNewer = NULL;
	cacheOlder = NULL;

	cacheBytes -= FrameBytes();
	cacheUnloads++;
	bounds.Clear();
	componentFrames.Clear();
	if ( packedFrames != NULL ) {
		Mem_Free16( packedFrames );
		packedFrames = NULL;
	}
}

/*
========================
idMD5Anim::ReadDelta
========================
*/
void idMD5Anim::ReadDelta() {
	idStr fileName;
	GeneratedFileName( fileName );

	float delta[3];
	if ( !fileSystem->ReadFileRange( fileName, framesOffset + numFileFloats * (int)sizeof( float ), delta, (int)sizeof( delta ) ) ) {
		common->FatalError( "Couldn't read the movement delta of anim '%s'", name.c_str() );
	}
	totaldelta.Set( LittleFloat( delta[0] ), LittleFloat( delta[1] ), LittleFloat( delta[2] ) );
	deltaRead = true;
}

/*
========================
idMD5Anim::FrameCacheStats
========================
*/
void idMD5Anim::FrameCacheStats( int & resident, int & bytes, int & loads, int & unloads ) {
	resident = 0;
	for ( const idMD5Anim * anim = cacheNewest; anim != NULL; anim = anim->cacheOlder ) {
		resident++;
	}
	bytes = cacheBytes;
	loads = cacheLoads;
	unloads = cacheUnloads;
}

#if PS2_D3BFG_DEBUG
/*
========================
idMD5Anim::VerifyFrames
========================
*/
static int CountDifferences( const void * a, const void * b, int count, int size ) {
	int differences = 0;
	for ( int i = 0; i < count; i++ ) {
		if ( memcmp( (const byte *)a + i * size, (const byte *)b + i * size, size ) != 0 ) {
			differences++;
		}
	}
	return differences;
}

bool idMD5Anim::VerifyFrames( int & differences ) const {
	differences = 0;
	// [PS2_D3BFG]: a cooked anim's frames are quantized: its cook measures what they lost.
	if ( boundsOffset < 0 || cooked != NULL ) {
		return true;
	}

	idStr fileName;
	GeneratedFileName( fileName );
	idMD5Anim full;
	idFileLocal file( fileSystem->OpenFileReadMemory( fileName ) );
	if ( !full.LoadBinary( file, fileSystem->GetTimestamp( name ) ) ) {
		return false;
	}

	UseFrames();
	const idVec3 delta = TotalMovementDelta();
	differences += ( numFrames != full.numFrames ) + ( frameRate != full.frameRate ) + ( animLength != full.animLength ) +
		( numJoints != full.numJoints ) + ( numAnimatedComponents != full.numAnimatedComponents );
	differences += CountDifferences( &delta, &full.totaldelta, 1, sizeof( idVec3 ) );
	if ( jointInfo.Num() != full.jointInfo.Num() || baseFrame.Num() != full.baseFrame.Num() ||
			bounds.Num() != full.bounds.Num() || componentFrames.Num() != full.componentFrames.Num() ) {
		differences++;
		return true;
	}
	differences += CountDifferences( jointInfo.Ptr(), full.jointInfo.Ptr(), jointInfo.Num(), sizeof( jointAnimInfo_t ) );
	differences += CountDifferences( baseFrame.Ptr(), full.baseFrame.Ptr(), baseFrame.Num(), sizeof( idJointQuat ) );
	differences += CountDifferences( bounds.Ptr(), full.bounds.Ptr(), bounds.Num(), sizeof( idBounds ) );
	differences += CountDifferences( componentFrames.Ptr(), full.componentFrames.Ptr(), componentFrames.Num(), sizeof( float ) );
	return true;
}
#endif
#endif

#if !defined( ID_PS2 )	// [PS2_D3BFG]: The PS2 writes no binary animations (see LoadAnim).
/*
========================
idMD5Anim::WriteBinary
========================
*/
void idMD5Anim::WriteBinary( idFile * file, ID_TIME_T sourceTimeStamp ) {

	if ( file == NULL ) {
		return;
	}

	file->WriteBig( B_ANIM_MD5_MAGIC );
	file->WriteBig( sourceTimeStamp );

	file->WriteBig( numFrames );
	file->WriteBig( frameRate );
	file->WriteBig( animLength );
	file->WriteBig( numJoints );
	file->WriteBig( numAnimatedComponents );

	file->WriteBig( bounds.Num() );
	for ( int i = 0; i < bounds.Num(); i++ ) {
		idBounds & b = bounds[i];
		file->WriteBig( b[0] );
		file->WriteBig( b[1] );
	}

	file->WriteBig( jointInfo.Num() );
	for ( int i = 0; i < jointInfo.Num(); i++ ) {
		jointAnimInfo_t & j = jointInfo[i];
		idStr jointName = animationLib.JointName( j.nameIndex );
		file->WriteString( jointName );
		file->WriteBig( j.parentNum );
		file->WriteBig( j.animBits );
		file->WriteBig( j.firstComponent );
	}

	file->WriteBig( baseFrame.Num() );
	for ( int i = 0; i < baseFrame.Num(); i++ ) {
		idJointQuat & j = baseFrame[i];
		file->WriteBig( j.q.x );
		file->WriteBig( j.q.y );
		file->WriteBig( j.q.z );
		file->WriteBig( j.q.w );
		file->WriteVec3( j.t );
	}

	file->WriteBig( componentFrames.Num() - JOINT_FRAME_PAD );
	for ( int i = 0; i < componentFrames.Num(); i++ ) {
		file->WriteFloat( componentFrames[i] );
	}

	//file->WriteString( name );
	file->WriteVec3( totaldelta );
	//file->WriteBig( ref_count );
}
#endif

/*
====================
idMD5Anim::IncreaseRefs
====================
*/
void idMD5Anim::IncreaseRefs() const {
	ref_count++;
}

/*
====================
idMD5Anim::DecreaseRefs
====================
*/
void idMD5Anim::DecreaseRefs() const {
	ref_count--;
}

/*
====================
idMD5Anim::NumRefs
====================
*/
int idMD5Anim::NumRefs() const {
	return ref_count;
}

/*
====================
idMD5Anim::GetFrameBlend
====================
*/
void idMD5Anim::GetFrameBlend( int framenum, frameBlend_t &frame ) const {
	frame.cycleCount	= 0;
	frame.backlerp		= 0.0f;
	frame.frontlerp		= 1.0f;

	// frame 1 is first frame
	framenum--;
	if ( framenum < 0 ) {
		framenum = 0;
	} else if ( framenum >= numFrames ) {
		framenum = numFrames - 1;
	}

	frame.frame1 = framenum;
	frame.frame2 = framenum;
}

/*
====================
idMD5Anim::ConvertTimeToFrame
====================
*/
void idMD5Anim::ConvertTimeToFrame( int time, int cyclecount, frameBlend_t &frame ) const {
	int frameTime;
	int frameNum;

	if ( numFrames <= 1 ) {
		frame.frame1		= 0;
		frame.frame2		= 0;
		frame.backlerp		= 0.0f;
		frame.frontlerp		= 1.0f;
		frame.cycleCount	= 0;
		return;
	}

	if ( time <= 0 ) {
		frame.frame1		= 0;
		frame.frame2		= 1;
		frame.backlerp		= 0.0f;
		frame.frontlerp		= 1.0f;
		frame.cycleCount	= 0;
		return;
	}
	
	frameTime			= time * frameRate;
	frameNum			= frameTime / 1000;
	frame.cycleCount	= frameNum / ( numFrames - 1 );

	if ( ( cyclecount > 0 ) && ( frame.cycleCount >= cyclecount ) ) {
		frame.cycleCount	= cyclecount - 1;
		frame.frame1		= numFrames - 1;
		frame.frame2		= frame.frame1;
		frame.backlerp		= 0.0f;
		frame.frontlerp		= 1.0f;
		return;
	}
	
	frame.frame1 = frameNum % ( numFrames - 1 );
	frame.frame2 = frame.frame1 + 1;
	if ( frame.frame2 >= numFrames ) {
		frame.frame2 = 0;
	}

	frame.backlerp	= ( frameTime % 1000 ) * 0.001f;
	frame.frontlerp	= 1.0f - frame.backlerp;
}

/*
====================
idMD5Anim::GetOrigin
====================
*/
void idMD5Anim::GetOrigin( idVec3 &offset, int time, int cyclecount ) const {
	offset = baseFrame[ 0 ].t;
	if ( !( jointInfo[ 0 ].animBits & ( ANIM_TX | ANIM_TY | ANIM_TZ ) ) ) {
		// just use the baseframe		
		return;
	}

#if defined( ID_PS2 )
	UseFrames();	// [PS2_D3BFG]: frames on first use
#endif

	frameBlend_t frame;
	ConvertTimeToFrame( time, cyclecount, frame );

#if defined( ID_PS2 )
	if ( cooked != NULL ) {	// [PS2_D3BFG]: a cooked anim's root, decoded
		idJointQuat first;
		idJointQuat second;
		DecodeCookedJoint( frame.frame1, 0, first );
		DecodeCookedJoint( frame.frame2, 0, second );
		offset = first.t * frame.frontlerp + second.t * frame.backlerp;
		if ( frame.cycleCount ) {
			offset += totaldelta * ( float )frame.cycleCount;
		}
		return;
	}
#endif

	const float *componentPtr1 = &componentFrames[ numAnimatedComponents * frame.frame1 + jointInfo[ 0 ].firstComponent ];
	const float *componentPtr2 = &componentFrames[ numAnimatedComponents * frame.frame2 + jointInfo[ 0 ].firstComponent ];

	if ( jointInfo[ 0 ].animBits & ANIM_TX ) {
		offset.x = *componentPtr1 * frame.frontlerp + *componentPtr2 * frame.backlerp;
		componentPtr1++;
		componentPtr2++;
	}

	if ( jointInfo[ 0 ].animBits & ANIM_TY ) {
		offset.y = *componentPtr1 * frame.frontlerp + *componentPtr2 * frame.backlerp;
		componentPtr1++;
		componentPtr2++;
	}

	if ( jointInfo[ 0 ].animBits & ANIM_TZ ) {
		offset.z = *componentPtr1 * frame.frontlerp + *componentPtr2 * frame.backlerp;
	}

	if ( frame.cycleCount ) {
		offset += totaldelta * ( float )frame.cycleCount;
	}
}

/*
====================
idMD5Anim::GetOriginRotation
====================
*/
void idMD5Anim::GetOriginRotation( idQuat &rotation, int time, int cyclecount ) const {
	int animBits = jointInfo[ 0 ].animBits;
	if ( !( animBits & ( ANIM_QX | ANIM_QY | ANIM_QZ ) ) ) {
		// just use the baseframe
		rotation = baseFrame[ 0 ].q;
		return;
	}

#if defined( ID_PS2 )
	UseFrames();	// [PS2_D3BFG]: frames on first use
#endif

	frameBlend_t frame;
	ConvertTimeToFrame( time, cyclecount, frame );

#if defined( ID_PS2 )
	if ( cooked != NULL ) {	// [PS2_D3BFG]: a cooked anim's root, decoded
		idJointQuat first;
		idJointQuat second;
		DecodeCookedJoint( frame.frame1, 0, first );
		DecodeCookedJoint( frame.frame2, 0, second );
		rotation.Slerp( first.q, second.q, frame.backlerp );
		return;
	}
#endif

	const float	*jointframe1 = &componentFrames[ numAnimatedComponents * frame.frame1 + jointInfo[ 0 ].firstComponent ];
	const float	*jointframe2 = &componentFrames[ numAnimatedComponents * frame.frame2 + jointInfo[ 0 ].firstComponent ];

	if ( animBits & ANIM_TX ) {
		jointframe1++;
		jointframe2++;
	}

	if ( animBits & ANIM_TY ) {
		jointframe1++;
		jointframe2++;
	}

	if ( animBits & ANIM_TZ ) {
		jointframe1++;
		jointframe2++;
	}

	idQuat q1;
	idQuat q2;

	switch( animBits & (ANIM_QX|ANIM_QY|ANIM_QZ) ) {
		case ANIM_QX:
			q1.x = jointframe1[0];
			q2.x = jointframe2[0];
			q1.y = baseFrame[ 0 ].q.y;
			q2.y = q1.y;
			q1.z = baseFrame[ 0 ].q.z;
			q2.z = q1.z;
			q1.w = q1.CalcW();
			q2.w = q2.CalcW();
			break;
		case ANIM_QY:
			q1.y = jointframe1[0];
			q2.y = jointframe2[0];
			q1.x = baseFrame[ 0 ].q.x;
			q2.x = q1.x;
			q1.z = baseFrame[ 0 ].q.z;
			q2.z = q1.z;
			q1.w = q1.CalcW();
			q2.w = q2.CalcW();
			break;
		case ANIM_QZ:
			q1.z = jointframe1[0];
			q2.z = jointframe2[0];
			q1.x = baseFrame[ 0 ].q.x;
			q2.x = q1.x;
			q1.y = baseFrame[ 0 ].q.y;
			q2.y = q1.y;
			q1.w = q1.CalcW();
			q2.w = q2.CalcW();
			break;
		case ANIM_QX|ANIM_QY:
			q1.x = jointframe1[0];
			q1.y = jointframe1[1];
			q2.x = jointframe2[0];
			q2.y = jointframe2[1];
			q1.z = baseFrame[ 0 ].q.z;
			q2.z = q1.z;
			q1.w = q1.CalcW();
			q2.w = q2.CalcW();
			break;
		case ANIM_QX|ANIM_QZ:
			q1.x = jointframe1[0];
			q1.z = jointframe1[1];
			q2.x = jointframe2[0];
			q2.z = jointframe2[1];
			q1.y = baseFrame[ 0 ].q.y;
			q2.y = q1.y;
			q1.w = q1.CalcW();
			q2.w = q2.CalcW();
			break;
		case ANIM_QY|ANIM_QZ:
			q1.y = jointframe1[0];
			q1.z = jointframe1[1];
			q2.y = jointframe2[0];
			q2.z = jointframe2[1];
			q1.x = baseFrame[ 0 ].q.x;
			q2.x = q1.x;
			q1.w = q1.CalcW();
			q2.w = q2.CalcW();
			break;
		case ANIM_QX|ANIM_QY|ANIM_QZ:
			q1.x = jointframe1[0];
			q1.y = jointframe1[1];
			q1.z = jointframe1[2];
			q2.x = jointframe2[0];
			q2.y = jointframe2[1];
			q2.z = jointframe2[2];
			q1.w = q1.CalcW();
			q2.w = q2.CalcW();
			break;
	}

	rotation.Slerp( q1, q2, frame.backlerp );
}

/*
====================
idMD5Anim::GetBounds
====================
*/
void idMD5Anim::GetBounds( idBounds &bnds, int time, int cyclecount ) const {
#if defined( ID_PS2 )
	UseFrames();	// [PS2_D3BFG]: frames on first use
#endif

	frameBlend_t frame;
	ConvertTimeToFrame( time, cyclecount, frame );

	bnds = bounds[ frame.frame1 ];
	bnds.AddBounds( bounds[ frame.frame2 ] );

	// origin position
	idVec3 offset = baseFrame[ 0 ].t;
#if defined( ID_PS2 )
	if ( cooked != NULL && ( jointInfo[ 0 ].animBits & ( ANIM_TX | ANIM_TY | ANIM_TZ ) ) ) {	// [PS2_D3BFG]: a cooked anim's root
		idJointQuat first;
		idJointQuat second;
		DecodeCookedJoint( frame.frame1, 0, first );
		DecodeCookedJoint( frame.frame2, 0, second );
		offset = first.t * frame.frontlerp + second.t * frame.backlerp;
	} else
#endif
	if ( jointInfo[ 0 ].animBits & ( ANIM_TX | ANIM_TY | ANIM_TZ ) ) {
		const float *componentPtr1 = &componentFrames[ numAnimatedComponents * frame.frame1 + jointInfo[ 0 ].firstComponent ];
		const float *componentPtr2 = &componentFrames[ numAnimatedComponents * frame.frame2 + jointInfo[ 0 ].firstComponent ];

		if ( jointInfo[ 0 ].animBits & ANIM_TX ) {
			offset.x = *componentPtr1 * frame.frontlerp + *componentPtr2 * frame.backlerp;
			componentPtr1++;
			componentPtr2++;
		}

		if ( jointInfo[ 0 ].animBits & ANIM_TY ) {
			offset.y = *componentPtr1 * frame.frontlerp + *componentPtr2 * frame.backlerp;
			componentPtr1++;
			componentPtr2++;
		}

		if ( jointInfo[ 0 ].animBits & ANIM_TZ ) {
			offset.z = *componentPtr1 * frame.frontlerp + *componentPtr2 * frame.backlerp;
		}
	}

	bnds[ 0 ] -= offset;
	bnds[ 1 ] -= offset;
}

/*
====================
DecodeInterpolatedFrames

====================
*/
int DecodeInterpolatedFrames( idJointQuat * joints, idJointQuat * blendJoints, int * lerpIndex, const float * frame1, const float * frame2,
							const jointAnimInfo_t * jointInfo, const int * index, const int numIndexes ) {
	int numLerpJoints = 0;
	for ( int i = 0; i < numIndexes; i++ ) {
		const int j = index[i];
		const jointAnimInfo_t * infoPtr = &jointInfo[j];

		const int animBits = infoPtr->animBits;
		if ( animBits != 0 ) {

			lerpIndex[numLerpJoints++] = j;

			idJointQuat * jointPtr = &joints[j];
			idJointQuat * blendPtr = &blendJoints[j];

			*blendPtr = *jointPtr;

			const float * jointframe1 = frame1 + infoPtr->firstComponent;
			const float * jointframe2 = frame2 + infoPtr->firstComponent;

			if ( animBits & (ANIM_TX|ANIM_TY|ANIM_TZ) ) {
				if ( animBits & ANIM_TX ) {
					jointPtr->t.x = *jointframe1++;
					blendPtr->t.x = *jointframe2++;
				}
				if ( animBits & ANIM_TY ) {
					jointPtr->t.y = *jointframe1++;
					blendPtr->t.y = *jointframe2++;
				}
				if ( animBits & ANIM_TZ ) {
					jointPtr->t.z = *jointframe1++;
					blendPtr->t.z = *jointframe2++;
				}
			}

			if ( animBits & (ANIM_QX|ANIM_QY|ANIM_QZ) ) {
				if ( animBits & ANIM_QX ) {
					jointPtr->q.x = *jointframe1++;
					blendPtr->q.x = *jointframe2++;
				}
				if ( animBits & ANIM_QY ) {
					jointPtr->q.y = *jointframe1++;
					blendPtr->q.y = *jointframe2++;
				}
				if ( animBits & ANIM_QZ ) {
					jointPtr->q.z = *jointframe1++;
					blendPtr->q.z = *jointframe2++;
				}
				jointPtr->q.w = jointPtr->q.CalcW();
				blendPtr->q.w = blendPtr->q.CalcW();
			}
		}
	}
	return numLerpJoints;
}

#if defined( ID_PS2 )
/*
====================
DecodeCookedInterpolatedFrames

[PS2_D3BFG]: DecodeInterpolatedFrames over a cooked anim's two frame records, each joint decoded.
====================
*/
static int DecodeCookedInterpolatedFrames( const ps2::game::anim::Head & head, idJointQuat * joints, idJointQuat * blendJoints, int * lerpIndex,
											const byte * frame1, const byte * frame2, const jointAnimInfo_t * jointInfo, const int * index, const int numIndexes ) {
	int numLerpJoints = 0;
	for ( int i = 0; i < numIndexes; i++ ) {
		const int j = index[i];
		if ( jointInfo[j].animBits == 0 ) {
			continue;
		}

		lerpIndex[numLerpJoints++] = j;
		idJointQuat * jointPtr = &joints[j];
		idJointQuat * blendPtr = &blendJoints[j];
		*blendPtr = *jointPtr;
		ps2::game::anim::DecodeJoint( head, frame1, j, jointPtr->q.ToFloatPtr(), jointPtr->t.ToFloatPtr() );
		ps2::game::anim::DecodeJoint( head, frame2, j, blendPtr->q.ToFloatPtr(), blendPtr->t.ToFloatPtr() );
	}
	return numLerpJoints;
}
#endif

/*
====================
idMD5Anim::GetInterpolatedFrame
====================
*/
void idMD5Anim::GetInterpolatedFrame( frameBlend_t &frame, idJointQuat *joints, const int *index, int numIndexes ) const {
	// copy the baseframe
	SIMDProcessor->Memcpy( joints, baseFrame.Ptr(), baseFrame.Num() * sizeof( baseFrame[ 0 ] ) );

	if ( numAnimatedComponents == 0 ) {
		// just use the base frame
		return;
	}

#if defined( ID_PS2 )
	UseFrames();	// [PS2_D3BFG]: frames on first use
#endif

	idJointQuat * blendJoints = (idJointQuat *)_alloca16( baseFrame.Num() * sizeof( blendJoints[ 0 ] ) );
	int * lerpIndex = (int *)_alloca16( baseFrame.Num() * sizeof( lerpIndex[ 0 ] ) );

	int numLerpJoints;
#if defined( ID_PS2 )
	if ( cooked != NULL ) {	// [PS2_D3BFG]: a cooked anim's records, decoded joint by joint
		numLerpJoints = DecodeCookedInterpolatedFrames( *cooked, joints, blendJoints, lerpIndex, CookedFrame( frame.frame1 ), CookedFrame( frame.frame2 ),
			jointInfo.Ptr(), index, numIndexes );
	} else
#endif
	{
		const float * frame1 = &componentFrames[frame.frame1 * numAnimatedComponents];
		const float * frame2 = &componentFrames[frame.frame2 * numAnimatedComponents];

		numLerpJoints = DecodeInterpolatedFrames( joints, blendJoints, lerpIndex, frame1, frame2, jointInfo.Ptr(), index, numIndexes );
	}

	SIMDProcessor->BlendJoints( joints, blendJoints, frame.backlerp, lerpIndex, numLerpJoints );

	if ( frame.cycleCount ) {
		joints[ 0 ].t += totaldelta * ( float )frame.cycleCount;
	}
}

/*
====================
DecodeSingleFrame

====================
*/
void DecodeSingleFrame( idJointQuat * joints, const float * frame,
						const jointAnimInfo_t * jointInfo, const int * index, const int numIndexes ) {
	for ( int i = 0; i < numIndexes; i++ ) {
		const int j = index[i];
		const jointAnimInfo_t * infoPtr = &jointInfo[j];

		const int animBits = infoPtr->animBits;
		if ( animBits != 0 ) {

			idJointQuat * jointPtr = &joints[j];

			const float * jointframe = frame + infoPtr->firstComponent;

			if ( animBits & (ANIM_TX|ANIM_TY|ANIM_TZ) ) {
				if ( animBits & ANIM_TX ) {
					jointPtr->t.x = *jointframe++;
				}
				if ( animBits & ANIM_TY ) {
					jointPtr->t.y = *jointframe++;
				}
				if ( animBits & ANIM_TZ ) {
					jointPtr->t.z = *jointframe++;
				}
			}

			if ( animBits & (ANIM_QX|ANIM_QY|ANIM_QZ) ) {
				if ( animBits & ANIM_QX ) {
					jointPtr->q.x = *jointframe++;
				}
				if ( animBits & ANIM_QY ) {
					jointPtr->q.y = *jointframe++;
				}
				if ( animBits & ANIM_QZ ) {
					jointPtr->q.z = *jointframe++;
				}
				jointPtr->q.w = jointPtr->q.CalcW();
			}
		}
	}
}

/*
====================
idMD5Anim::GetSingleFrame
====================
*/
void idMD5Anim::GetSingleFrame( int framenum, idJointQuat *joints, const int *index, int numIndexes ) const {
	// copy the baseframe
	SIMDProcessor->Memcpy( joints, baseFrame.Ptr(), baseFrame.Num() * sizeof( baseFrame[ 0 ] ) );

	if ( framenum == 0 || numAnimatedComponents == 0 ) {
		// just use the base frame
		return;
	}

#if defined( ID_PS2 )
	UseFrames();	// [PS2_D3BFG]: frames on first use
#endif

#if defined( ID_PS2 )
	if ( cooked != NULL ) {	// [PS2_D3BFG]: a cooked anim's record, decoded joint by joint
		const byte * record = CookedFrame( framenum );
		for ( int i = 0; i < numIndexes; i++ ) {
			const int j = index[i];
			if ( jointInfo[j].animBits != 0 ) {
				ps2::game::anim::DecodeJoint( *cooked, record, j, joints[j].q.ToFloatPtr(), joints[j].t.ToFloatPtr() );
			}
		}
		return;
	}
#endif

	const float * frame = &componentFrames[framenum * numAnimatedComponents];

	DecodeSingleFrame( joints, frame, jointInfo.Ptr(), index, numIndexes );
}

/*
====================
idMD5Anim::CheckModelHierarchy
====================
*/
void idMD5Anim::CheckModelHierarchy( const idRenderModel *model ) const {
	if ( jointInfo.Num() != model->NumJoints() ) {
		if ( !fileSystem->InProductionMode() ) {
			gameLocal.Warning( "Model '%s' has different # of joints than anim '%s'", model->Name(), name.c_str() );
		} else {
			//gameLocal.Warning( "Model '%s' has different # of joints than anim '%s'", model->Name(), name.c_str() );
			return;
		}
	}

	const idMD5Joint *modelJoints = model->GetJoints();
	for( int i = 0; i < jointInfo.Num(); i++ ) {
		int jointNum = jointInfo[ i ].nameIndex;
		if ( modelJoints[ i ].name != animationLib.JointName( jointNum ) ) {
			gameLocal.Error( "Model '%s''s joint names don't match anim '%s''s", model->Name(), name.c_str() );
		}
		int parent;
		if ( modelJoints[ i ].parent ) {
			parent = modelJoints[ i ].parent - modelJoints;
		} else {
			parent = -1;
		}
		if ( parent != jointInfo[ i ].parentNum ) {
			gameLocal.Error( "Model '%s' has different joint hierarchy than anim '%s'", model->Name(), name.c_str() );
		}
	}
}

/***********************************************************************

	idAnimManager

***********************************************************************/

/*
====================
idAnimManager::idAnimManager
====================
*/
idAnimManager::idAnimManager() {
}

/*
====================
idAnimManager::~idAnimManager
====================
*/
idAnimManager::~idAnimManager() {
	Shutdown();
}

/*
====================
idAnimManager::Shutdown
====================
*/
void idAnimManager::Shutdown() {
	animations.DeleteContents();
	jointnames.Clear();
	jointnamesHash.Free();
}

/*
====================
idAnimManager::GetAnim
====================
*/
idMD5Anim *idAnimManager::GetAnim( const char *name ) {
	idMD5Anim **animptrptr;
	idMD5Anim *anim;

	// see if it has been asked for before
	animptrptr = NULL;
	if ( animations.Get( name, &animptrptr ) ) {
		anim = *animptrptr;
	} else {
		idStr extension;
		idStr filename = name;

		filename.ExtractFileExtension( extension );
		if ( extension != MD5_ANIM_EXT ) {
			return NULL;
		}

		anim = new (TAG_ANIM) idMD5Anim();
		if ( !anim->LoadAnim( filename ) ) {
			gameLocal.Warning( "Couldn't load anim: '%s'", filename.c_str() );
			delete anim;
			anim = NULL;
		}
		animations.Set( filename, anim );
	}

	return anim;
}

/*
================
idAnimManager::Preload
================
*/
void idAnimManager::Preload( const idPreloadManifest &manifest ) {
	if ( manifest.NumResources() >= 0 ) {
		common->Printf( "Preloading anims...\n" );
		int	start = Sys_Milliseconds();
		int numLoaded = 0;
		for ( int i = 0; i < manifest.NumResources(); i++ ) {
			const preloadEntry_s & p = manifest.GetPreloadByIndex( i );
			if ( p.resType == PRELOAD_ANIM ) {
				GetAnim( p.resourceName );
				numLoaded++;
			}
		}
		int	end = Sys_Milliseconds();
		common->Printf( "%05d anims preloaded ( or were already loaded ) in %5.1f seconds\n", numLoaded, ( end - start ) * 0.001 );
		common->Printf( "----------------------------------------\n" );
	}
}

#if defined( ID_PS2 ) && PS2_D3BFG_DEBUG
/*
================
idAnimManager::VerifyFrames
================
*/
void idAnimManager::VerifyFrames( int & anims, int & differences, int & failures ) const {
	anims = 0;
	differences = 0;
	failures = 0;
	for ( int i = 0; i < animations.Num(); i++ ) {
		idMD5Anim * const * animptr = animations.GetIndex( i );
		if ( animptr == NULL || *animptr == NULL ) {
			continue;
		}

		int animDifferences = 0;
		anims++;
		if ( !( *animptr )->VerifyFrames( animDifferences ) ) {
			failures++;
			common->Printf( "verifyanims: could not read %s whole\n", ( *animptr )->Name() );
		} else if ( animDifferences != 0 ) {
			common->Printf( "verifyanims: %s differs in %d values\n", ( *animptr )->Name(), animDifferences );
		}
		differences += animDifferences;
	}
}
#endif

/*
================
idAnimManager::ReloadAnims
================
*/
void idAnimManager::ReloadAnims() {
	int			i;
	idMD5Anim	**animptr;

	for( i = 0; i < animations.Num(); i++ ) {
		animptr = animations.GetIndex( i );
		if ( animptr != NULL && *animptr != NULL ) {
			( *animptr )->Reload();
		}
	}
}

/*
================
idAnimManager::JointIndex
================
*/
int	idAnimManager::JointIndex( const char *name ) {
	int i, hash;

	hash = jointnamesHash.GenerateKey( name );
	for ( i = jointnamesHash.First( hash ); i != -1; i = jointnamesHash.Next( i ) ) {
		if ( jointnames[i].Cmp( name ) == 0 ) {
			return i;
		}
	}

	i = jointnames.Append( name );
	jointnamesHash.Add( hash, i );
	return i;
}

/*
================
idAnimManager::JointName
================
*/
const char *idAnimManager::JointName( int index ) const {
	return jointnames[ index ];
}

/*
================
idAnimManager::ListAnims
================
*/
void idAnimManager::ListAnims() const {
	int			i;
	idMD5Anim	**animptr;
	idMD5Anim	*anim;
	size_t		size;
	size_t		s;
	size_t		namesize;
	int			num;

	num = 0;
	size = 0;
	for( i = 0; i < animations.Num(); i++ ) {
		animptr = animations.GetIndex( i );
		if ( animptr != NULL && *animptr != NULL ) {
			anim = *animptr;
			s = anim->Size();
			gameLocal.Printf( "%8d bytes : %2d refs : %s\n", s, anim->NumRefs(), anim->Name() );
			size += s;
			num++;
		}
	}

	namesize = jointnames.Size() + jointnamesHash.Size();
	for( i = 0; i < jointnames.Num(); i++ ) {
		namesize += jointnames[ i ].Size();
	}

	gameLocal.Printf( "\n%d memory used in %d anims\n", size, num );
	gameLocal.Printf( "%d memory used in %d joint names\n", namesize, jointnames.Num() );
}

/*
================
idAnimManager::FlushUnusedAnims
================
*/
void idAnimManager::FlushUnusedAnims() {
	int						i;
	idMD5Anim				**animptr;
	idList<idMD5Anim *>		removeAnims;
	
	for( i = 0; i < animations.Num(); i++ ) {
		animptr = animations.GetIndex( i );
		if ( animptr != NULL && *animptr != NULL ) {
			if ( ( *animptr )->NumRefs() <= 0 ) {
				removeAnims.Append( *animptr );
			}
		}
	}

	for( i = 0; i < removeAnims.Num(); i++ ) {
		animations.Remove( removeAnims[ i ]->Name() );
		delete removeAnims[ i ];
	}
}
