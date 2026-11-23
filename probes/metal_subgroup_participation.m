#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>
int main(int argc,const char **argv) { @autoreleasepool {
    if(argc!=2)return 2;
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();if(!device)return 2;
    id<MTLCommandQueue> queue=[device newCommandQueue];unsigned failures=0,checks=0;
    for(NSString *operation in @[@"shuffle",@"ballot",@"redux"])for(NSString *mode in @[@"optimized",@"debug"]){
        NSString *name=[NSString stringWithFormat:@"%@-%@",operation,mode];
        NSString *prefix=[@(argv[1]) stringByAppendingPathComponent:name];NSError *error=nil;
        NSString *source=[NSString stringWithContentsOfFile:[prefix stringByAppendingString:@".metal"] encoding:NSUTF8StringEncoding error:&error];
        if(!source){fprintf(stderr,"source: %s\n",error.description.UTF8String);return 2;}
        MTLCompileOptions *options=[MTLCompileOptions new];options.mathMode=MTLMathModeSafe;
        id<MTLLibrary> library=[device newLibraryWithSource:source options:options error:&error];
        if(!library){fprintf(stderr,"compile: %s\n",error.description.UTF8String);return 2;}
        id<MTLComputePipelineState> pipeline=[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"main0"] error:&error];
        if(!pipeline){fprintf(stderr,"pipeline: %s\n",error.description.UTF8String);return 2;}
        id<MTLBuffer> output=[device newBufferWithLength:256 options:MTLResourceStorageModeShared];memset(output.contents,0xcd,256);
        id<MTLCommandBuffer> command=[queue commandBuffer];id<MTLComputeCommandEncoder> encoder=[command computeCommandEncoder];
        [encoder setComputePipelineState:pipeline];[encoder setBuffer:output offset:0 atIndex:0];
        [encoder dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(32,2,1)];
        [encoder endEncoding];[command commit];[command waitUntilCompleted];
        if(command.status!=MTLCommandBufferStatusCompleted){fprintf(stderr,"GPU: %s\n",command.error.description.UTF8String);return 2;}
        NSData *expected=[NSData dataWithContentsOfFile:[prefix stringByAppendingString:@".expected"]];if(expected.length!=256)return 2;
        const uint32_t *actual=output.contents,*wanted=expected.bytes;unsigned wrong=0;
        for(unsigned i=0;i<64;i++)wrong+=actual[i]!=wanted[i];
        checks++;failures+=wrong!=0;printf("%s %s: %u/64 mismatches\n",wrong?"FAIL":"PASS",name.UTF8String,wrong);
    }
    printf("Metal subgroup proof: %u checks, %u failed\n",checks,failures);return failures?1:0;
}}
