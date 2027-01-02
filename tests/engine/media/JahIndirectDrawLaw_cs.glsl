// A TEST JOB, not product media (engine.indirect_draw_gpu_written registers it): writes two ranges of records and the two
// draw commands that draw them. The asked counts come from a buffer, so the host never writes a command.
@insertpiece( SetCrossPlatformSettings )

layout( std430, ogre_U0 ) readonly restrict buffer askLayout { uvec4 ask; };        // x, y the ranges' counts, z the round
layout( std430, ogre_U1 ) writeonly restrict buffer recordLayout { uvec2 records[]; };   // x the cell, y the id word
layout( std430, ogre_U2 ) writeonly restrict buffer commandLayout { uint command[]; };

layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

void main()
{
	uint id = gl_GlobalInvocationID.x;   // 128 threads: 64 records a range
	uint range = id / 64u;
	uint i = id % 64u;
	if( i < ( range == 0u ? ask.x : ask.y ) )
		records[id] = uvec2( range * 64u + ( i * 5u + ask.z ) % 64u, ask.z * 65536u + id + 1u );
	if( i == 0u )
	{
		command[range * 4u + 0u] = 384u;                            // a cluster's 128 triangles
		command[range * 4u + 1u] = range == 0u ? ask.x : ask.y;     // the records drawn
		command[range * 4u + 2u] = 0u;
		command[range * 4u + 3u] = range * 64u;                     // the range's first record
	}
}
