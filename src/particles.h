


#pragma once
#include <vector>
#include <random>
#include <cstdint>

struct MCPart {
    float x, y;        
    float vx, vy;      
    float age, life;   
    float size;        
    float half;        
    float uo, vo;      
    int   tex;         
    int   win;         
    bool  stopped;     
    bool  crit = false; 
    float depth = 0;    
    float r = 0, g = 0, b = 0;   
};

extern std::vector<MCPart> g_parts;

float Pr01();                                    
// M0 回放指纹：不推进当前序列，取出后续 4 个随机输出作为 RNG 状态快照
void  PrProbe(uint32_t out[4]);
void  PartVel(MCPart& p, float xa, float ya, float za, float bs);   
float PartLife();                                
float PartSize(float extra, float bs);
void  PartCap();                                 
void  SpawnBreakBurst(float bx0, float byB, float bs, int kind, int win);   
void  SpawnHitChip(float bx0, float byB, float bs, int kind, int win);      
void  UpdateParts(float dt);                     
