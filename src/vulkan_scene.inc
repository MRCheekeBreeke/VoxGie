// Experimental offscreen Vulkan renderer. Vulkan handles geometry, shading and
// depth. SDL presents a pipelined readback; this is not a swapchain backend.
static constexpr std::uint32_t scene_vert_spv[]={
#include "vulkan_vert_spv.inc"
};
static constexpr std::uint32_t scene_frag_spv[]={
#include "vulkan_frag_spv.inc"
};
class VulkanScene {
#define VK_GLOBAL(X) X(vkCreateInstance)
#define VK_INSTANCE(X) X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFormatProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define VK_DEVICE(X) X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkQueueSubmit) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) X(vkUnmapMemory) X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCmdBindDescriptorSets) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindVertexBuffers) X(vkCmdPushConstants) X(vkCmdDraw) X(vkCmdCopyImageToBuffer) X(vkCmdPipelineBarrier)
#define VK_DECLARE(name) PFN_##name name##_ = nullptr;
    VK_GLOBAL(VK_DECLARE) VK_INSTANCE(VK_DECLARE) VK_DEVICE(VK_DECLARE)
#undef VK_DECLARE
    PFN_vkGetInstanceProcAddr get_=nullptr;
    void* loader_=nullptr;
    VkInstance instance_=VK_NULL_HANDLE;
    VkPhysicalDevice physical_=VK_NULL_HANDLE;
    VkDevice device_=VK_NULL_HANDLE;
    VkQueue queue_=VK_NULL_HANDLE;
    VkCommandPool pool_=VK_NULL_HANDLE;
    VkCommandBuffer command_=VK_NULL_HANDLE;
    VkFence fence_=VK_NULL_HANDLE;
    VkRenderPass pass_=VK_NULL_HANDLE;
    VkFramebuffer framebuffer_=VK_NULL_HANDLE;
    VkDescriptorSetLayout material_layout_=VK_NULL_HANDLE;
    VkDescriptorPool material_pool_=VK_NULL_HANDLE;
    VkDescriptorSet material_set_=VK_NULL_HANDLE;
    VkBuffer material_buffer_=VK_NULL_HANDLE;
    VkDeviceMemory material_memory_=VK_NULL_HANDLE;
    VkPipelineLayout layout_=VK_NULL_HANDLE;
    VkPipeline pipeline_=VK_NULL_HANDLE,terrain_pipeline_=VK_NULL_HANDLE;
    VkImage color_=VK_NULL_HANDLE,depth_=VK_NULL_HANDLE;
    VkDeviceMemory color_memory_=VK_NULL_HANDLE,depth_memory_=VK_NULL_HANDLE;
    VkImageView color_view_=VK_NULL_HANDLE,depth_view_=VK_NULL_HANDLE;
    VkBuffer readback_[2]{VK_NULL_HANDLE,VK_NULL_HANDLE},vertices_=VK_NULL_HANDLE;
    VkDeviceMemory readback_memory_[2]{VK_NULL_HANDLE,VK_NULL_HANDLE},vertex_memory_=VK_NULL_HANDLE;
    void* readback_data_[2]{nullptr,nullptr};
    bool asynchronous_=false;
    int submitted_readback_=-1,next_readback_=0;
    void* vertex_data_=nullptr;
    VkDeviceSize vertex_capacity_=0;
    VkPhysicalDeviceMemoryProperties memory_properties_{};
    VkPhysicalDeviceProperties device_properties_{};
    std::string error_;
    std::uint32_t width=960, height=540;
    std::size_t max_mesh_bytes_=128u*1024u*1024u;
    struct Vertex {
        float x,y,z,r,g,b,nx,ny,nz;std::uint8_t lr,lg,lb,pad=0;
        static std::uint8_t light(float v) {return static_cast<std::uint8_t>(std::lround(std::clamp(v,0.f,1.f)*255.f));}
        Vertex(float x_,float y_,float z_,float r_,float g_,float b_,float nx_,float ny_,float nz_,float lr_=0,float lg_=0,float lb_=0)
            :x(x_),y(y_),z(z_),r(r_),g(g_),b(b_),nx(nx_),ny(ny_),nz(nz_),lr(light(lr_)),lg(light(lg_)),lb(light(lb_)) {}
    };
    static_assert(sizeof(Vertex)==40);
    struct Mesh { std::array<std::uint64_t,36> signature{}; std::vector<Vertex> vertices; std::uint64_t checked_epoch=0; std::uint32_t first_vertex=0; bool rejected=false; std::uint64_t memory_generation=0; bool dirty=false; std::uint64_t priority_generation=0; std::size_t required_bytes=0; };
    std::unordered_map<Vec3,Mesh,Vec3Hash> meshes_;
    MeshArena arena_;
    std::unique_ptr<TerrainMeshWorker<Vertex>> worker_;
    std::unique_ptr<EntityMeshWorker<Vertex>> entity_worker_;
    std::vector<Vec3> dirty_meshes_;
    struct EntityMeshCache {std::uint64_t revision{};Vec3 anchor{};std::vector<Vertex> vertices;bool rejected=false;std::uint64_t memory_generation=0;};
    std::unordered_map<std::uint64_t,EntityMeshCache> entity_meshes_;
    std::vector<Vertex> entity_frame_,sun_frame_;
    struct EntityPoseKey {
        std::uint64_t id,revision;Vec3 origin,pivot;double offset,angle;int axis,sign;std::size_t vertices;bool rotating;
        bool is_6d=false;Vec3d com_pos{},local_com{};Quatd orient{};
        bool operator==(const EntityPoseKey&) const = default;
    };
    std::vector<EntityPoseKey> cached_entity_poses_;
    bool entity_frame_valid_=false;
    VkDeviceSize uploaded_dynamic_offset_=VK_WHOLE_SIZE,uploaded_avatar_offset_=VK_WHOLE_SIZE;
    std::shared_ptr<const ChunkOrderView> order_;
    std::shared_ptr<const Cache> previous_cache_;
    std::size_t cursor_=0, mesh_bytes_=0;
    std::uint64_t cache_epoch_=0,signature_checks_=0,memory_generation_=0,mesh_builds_=0,priority_generation_=0;
    Vector priority_eye_{};bool farthest_valid_=false;double farthest_distance_=0;Vec3 priority_chunk_{std::numeric_limits<std::int64_t>::min(),0,0};
    std::size_t rejected_meshes_=0;
    std::uint64_t geometry_uploads_=0, geometry_upload_bytes_=0, upload_bytes_=0;
    Vec3 cached_origin_{std::numeric_limits<std::int64_t>::min(),0,0};
    std::vector<AvatarPose> cached_players_;
    std::uint64_t cached_skin_revision_=0;
    std::vector<Vertex> avatar_cache_;
    std::size_t rejected_entities_=0;
    static constexpr std::array<Vec3,6> neighbors={Vec3{-1,0,0},Vec3{1,0,0},Vec3{0,-1,0},Vec3{0,1,0},Vec3{0,0,-1},Vec3{0,0,1}};
    static Vec3 add(Vec3 a,Vec3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
    std::array<std::uint64_t,36> signature(const Cache& cache,Vec3 c) {++signature_checks_;return cache.mesh_signature(c);}
    void erase(typename std::unordered_map<Vec3,Mesh,Vec3Hash>::iterator it) {
        auto bytes=it->second.vertices.size()*sizeof(Vertex);mesh_bytes_-=bytes;
        if(bytes) {if(!arena_.release(it->second.first_vertex,it->second.vertices.size()))throw std::runtime_error("invalid mesh arena release");++memory_generation_;}
        if(it->second.rejected)--rejected_meshes_;
        farthest_valid_=false;meshes_.erase(it);
    }
    double priority_distance(Vec3 c) const {
        double x=c.x*16.0+8-priority_eye_.x,y=c.y*16.0+8-priority_eye_.y,z=c.z*16.0+8-priority_eye_.z;
        return x*x+y*y+z*z;
    }
    bool may_fit(Vec3 target,std::size_t bytes) {
        if(bytes>max_mesh_bytes_)return false;
        if(bytes<=max_mesh_bytes_-mesh_bytes_)return true;
        if(!farthest_valid_) {
            farthest_distance_=0;for(const auto& [c,m]:meshes_)if(!m.vertices.empty())farthest_distance_=std::max(farthest_distance_,priority_distance(c));
            farthest_valid_=true;
        }
        return priority_distance(target)<farthest_distance_;
    }
    void evict_farther(Vec3 target,std::size_t bytes) {
        if(bytes<=max_mesh_bytes_-mesh_bytes_)return;
        std::vector<MeshEvictionCandidate> candidates;candidates.reserve(meshes_.size());
        for(const auto& [coord,mesh]:meshes_)if(!mesh.vertices.empty())candidates.push_back({coord,priority_distance(coord),mesh.vertices.size()*sizeof(Vertex)});
        auto plan=mesh_eviction_plan(std::move(candidates),priority_distance(target),bytes-(max_mesh_bytes_-mesh_bytes_));
        for(auto coord:plan) {
            auto it=meshes_.find(coord);if(it==meshes_.end())continue;
            auto sig=it->second.signature;auto bytes=it->second.vertices.size()*sizeof(Vertex);erase(it);
            meshes_.emplace(coord,Mesh{sig,{},0,0,true,memory_generation_,false,priority_generation_,bytes});++rejected_meshes_;
        }
    }
    void compact_arena() {
        arena_.clear();dirty_meshes_.clear();
        for(auto& [coord,mesh]:meshes_) {
            if(mesh.vertices.empty())continue;
            auto pos=arena_.allocate(mesh.vertices.size());
            if(!pos)throw std::runtime_error("mesh arena compaction failed");
            mesh.first_vertex=static_cast<std::uint32_t>(*pos);mesh.dirty=true;dirty_meshes_.push_back(coord);
        }
    }
    static std::vector<Vertex> encode_mesh(const std::vector<MeshQuad>& faces) {
        std::vector<Vertex> out;out.reserve(faces.size()*6);
        for(const auto& q:faces) {
            auto key=q.light_key;
            RgbLight light{std::uint8_t((key>>4)&15),std::uint8_t((key>>8)&15),std::uint8_t((key>>12)&15)};
            constexpr std::array<int,6> standard={0,1,2,0,2,3}, flipped={1,2,3,1,3,0};
            const auto& triangles=q.ambient[0]+q.ambient[2]>q.ambient[1]+q.ambient[3] ? flipped : standard;
            for(int i : triangles) { auto p=q.corners[i]; out.push_back({float(p.x),float(p.y),float(p.z),float(q.material),ambient_factor(q.ambient[i]),float(key&15)/15.0f,float(q.axis==0?q.direction:0),float(q.axis==1?q.direction:0),float(q.axis==2?q.direction:0),light.r/15.0f,light.g/15.0f,light.b/15.0f}); }
        }
        return out;
    }
    static std::vector<Vertex> encode_entity(const EntityMesh& mesh) {return encode_mesh(mesh.quads);}
    void install_entity(std::uint64_t id,std::uint64_t revision,Vec3 anchor,std::vector<Vertex> vertices) {
        auto old=entity_meshes_.find(id);
        if(old!=entity_meshes_.end()) {
            auto old_bytes=old->second.vertices.size()*sizeof(Vertex);
            mesh_bytes_-=old_bytes;if(old_bytes)++memory_generation_;
            if(old->second.rejected)--rejected_entities_;
            entity_meshes_.erase(old);
        }
        EntityMeshCache out{revision,anchor,{}};auto bytes=vertices.size()*sizeof(Vertex);
        if(bytes<=max_mesh_bytes_-mesh_bytes_) {out.vertices=std::move(vertices);mesh_bytes_+=bytes;}
        else {out.rejected=true;out.memory_generation=memory_generation_;++rejected_entities_;}
        entity_meshes_.emplace(id,std::move(out));
    }
    void install_mesh(Vec3 c,const std::array<std::uint64_t,36>& sig,std::vector<Vertex> out) {
        auto it=meshes_.find(c);if(it!=meshes_.end())erase(it);
        std::size_t bytes=out.size()*sizeof(Vertex);
        evict_farther(c,bytes);
        if(bytes>max_mesh_bytes_-mesh_bytes_) {meshes_.emplace(c,Mesh{sig,{},cache_epoch_,0,true,memory_generation_,false,priority_generation_,bytes});++rejected_meshes_;return;}
        auto pos=arena_.allocate(out.size());
        if(!pos) {compact_arena();pos=arena_.allocate(out.size());}
        if(!pos) throw std::runtime_error("mesh arena exhausted");
        const bool dirty=!out.empty();
        mesh_bytes_+=bytes;farthest_valid_=false;meshes_.emplace(c,Mesh{sig,std::move(out),cache_epoch_,static_cast<std::uint32_t>(*pos),false,0,dirty});
        if(dirty)dirty_meshes_.push_back(c);
        return;
    }
    bool update_one(const Cache& cache,Vec3 c) {
        auto current=cache.get(c);auto it=meshes_.find(c);
        if(!current || current->empty) {if(it!=meshes_.end())erase(it);return false;}
        auto sig=signature(cache,c);
        if(it!=meshes_.end() && it->second.signature==sig && (!it->second.rejected || (it->second.memory_generation==memory_generation_ && it->second.priority_generation==priority_generation_))) {it->second.checked_epoch=cache_epoch_;return false;}
        ++mesh_builds_;auto faces=build_terrain_mesh(cache,c);install_mesh(c,sig,encode_mesh(faces));return true;
    }
    void require(VkResult r,const char* what) { if(r!=VK_SUCCESS) throw std::runtime_error(std::string(what)+" ("+std::to_string(r)+")"); }
    uint32_t memory_type(uint32_t bits,VkMemoryPropertyFlags flags) {
        for(uint32_t i=0;i<memory_properties_.memoryTypeCount;++i) if((bits&(1u<<i)) && (memory_properties_.memoryTypes[i].propertyFlags&flags)==flags) return i;
        throw std::runtime_error("Vulkan memory type unavailable");
    }
    void buffer(VkDeviceSize bytes,VkBufferUsageFlags usage,VkMemoryPropertyFlags flags,VkBuffer& out,VkDeviceMemory& memory) {
        VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; b.size=bytes;b.usage=usage;b.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        require(vkCreateBuffer_(device_,&b,nullptr,&out),"create buffer");
        VkMemoryRequirements req{}; vkGetBufferMemoryRequirements_(device_,out,&req);
        VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};a.allocationSize=req.size;a.memoryTypeIndex=memory_type(req.memoryTypeBits,flags);
        require(vkAllocateMemory_(device_,&a,nullptr,&memory),"allocate buffer memory");
        require(vkBindBufferMemory_(device_,out,memory,0),"bind buffer memory");
    }
    void image(VkFormat format,VkImageUsageFlags usage,VkImageAspectFlags aspect,VkImage& out,VkDeviceMemory& memory,VkImageView& view) {
        VkImageCreateInfo i{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; i.imageType=VK_IMAGE_TYPE_2D;i.format=format;i.extent={width,height,1};i.mipLevels=1;i.arrayLayers=1;i.samples=VK_SAMPLE_COUNT_1_BIT;i.tiling=VK_IMAGE_TILING_OPTIMAL;i.usage=usage;i.sharingMode=VK_SHARING_MODE_EXCLUSIVE;i.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        require(vkCreateImage_(device_,&i,nullptr,&out),"create image");
        VkMemoryRequirements req{};vkGetImageMemoryRequirements_(device_,out,&req);
        VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};a.allocationSize=req.size;a.memoryTypeIndex=memory_type(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        require(vkAllocateMemory_(device_,&a,nullptr,&memory),"allocate image memory");
        require(vkBindImageMemory_(device_,out,memory,0),"bind image memory");
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};v.image=out;v.viewType=VK_IMAGE_VIEW_TYPE_2D;v.format=format;v.subresourceRange={aspect,0,1,0,1};
        require(vkCreateImageView_(device_,&v,nullptr,&view),"create image view");
    }
    void create_pipeline() {
        VkAttachmentDescription a[2]{};
        a[0].format=VK_FORMAT_R8G8B8A8_UNORM;a[0].samples=VK_SAMPLE_COUNT_1_BIT;a[0].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a[0].storeOp=VK_ATTACHMENT_STORE_OP_STORE;a[0].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a[0].stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;a[0].initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;a[0].finalLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        VkFormat depth_format=VK_FORMAT_UNDEFINED;
        for(auto f : {VK_FORMAT_D32_SFLOAT,VK_FORMAT_D16_UNORM}) { VkFormatProperties props{};vkGetPhysicalDeviceFormatProperties_(physical_,f,&props);if(props.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {depth_format=f;break;} }
        if(depth_format==VK_FORMAT_UNDEFINED) throw std::runtime_error("No depth format");
        a[1].format=depth_format;a[1].samples=VK_SAMPLE_COUNT_1_BIT;a[1].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a[1].storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;a[1].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a[1].stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;a[1].initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;a[1].finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference col{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},dep{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=1;sub.pColorAttachments=&col;sub.pDepthStencilAttachment=&dep;
        VkSubpassDependency dependencies[2]{};
        dependencies[0].srcSubpass=VK_SUBPASS_EXTERNAL;dependencies[0].dstSubpass=0;dependencies[0].srcStageMask=VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;dependencies[0].dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;dependencies[0].dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[1].srcSubpass=0;dependencies[1].dstSubpass=VK_SUBPASS_EXTERNAL;dependencies[1].srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;dependencies[1].dstStageMask=VK_PIPELINE_STAGE_TRANSFER_BIT;dependencies[1].srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;dependencies[1].dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rp.attachmentCount=2;rp.pAttachments=a;rp.subpassCount=1;rp.pSubpasses=&sub;rp.dependencyCount=2;rp.pDependencies=dependencies;
        require(vkCreateRenderPass_(device_,&rp,nullptr,&pass_),"create render pass");
        image(a[0].format,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT,color_,color_memory_,color_view_);
        image(depth_format,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_IMAGE_ASPECT_DEPTH_BIT,depth_,depth_memory_,depth_view_);
        VkImageView attachments[]={color_view_,depth_view_}; VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=pass_;fb.attachmentCount=2;fb.pAttachments=attachments;fb.width=width;fb.height=height;fb.layers=1;
        require(vkCreateFramebuffer_(device_,&fb,nullptr,&framebuffer_),"create framebuffer");
        VkDescriptorSetLayoutBinding binding{};binding.binding=0;binding.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;binding.descriptorCount=1;binding.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};dl.bindingCount=1;dl.pBindings=&binding;
        require(vkCreateDescriptorSetLayout_(device_,&dl,nullptr,&material_layout_),"create material layout");
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};dp.maxSets=1;dp.poolSizeCount=1;dp.pPoolSizes=&pool_size;
        require(vkCreateDescriptorPool_(device_,&dp,nullptr,&material_pool_),"create material pool");
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};da.descriptorPool=material_pool_;da.descriptorSetCount=1;da.pSetLayouts=&material_layout_;
        require(vkAllocateDescriptorSets_(device_,&da,&material_set_),"allocate material set");
        buffer(sizeof(material_pixels),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,material_buffer_,material_memory_);
        void* mapped=nullptr;require(vkMapMemory_(device_,material_memory_,0,sizeof(material_pixels),0,&mapped),"map material atlas");
        std::memcpy(mapped,material_pixels.data(),sizeof(material_pixels));vkUnmapMemory_(device_,material_memory_);
        VkDescriptorBufferInfo bi{material_buffer_,0,sizeof(material_pixels)};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=material_set_;write.dstBinding=0;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;write.pBufferInfo=&bi;
        vkUpdateDescriptorSets_(device_,1,&write,0,nullptr);
        VkPushConstantRange range{};range.stageFlags=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;range.size=128;
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pl.pushConstantRangeCount=1;pl.pPushConstantRanges=&range;pl.setLayoutCount=1;pl.pSetLayouts=&material_layout_;
        require(vkCreatePipelineLayout_(device_,&pl,nullptr,&layout_),"create pipeline layout");
        VkShaderModule vert=VK_NULL_HANDLE,frag=VK_NULL_HANDLE;
        try {
            VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};sm.codeSize=sizeof(scene_vert_spv);sm.pCode=scene_vert_spv;
            require(vkCreateShaderModule_(device_,&sm,nullptr,&vert),"create vertex shader");
            sm.codeSize=sizeof(scene_frag_spv);sm.pCode=scene_frag_spv;
            require(vkCreateShaderModule_(device_,&sm,nullptr,&frag),"create fragment shader");
            VkPipelineShaderStageCreateInfo stages[2]{};
            for(auto& s:stages) { s.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;s.pName="main"; }
            stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;stages[0].module=vert;stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;stages[1].module=frag;
            VkVertexInputBindingDescription binding{0,sizeof(Vertex),VK_VERTEX_INPUT_RATE_VERTEX};
            VkVertexInputAttributeDescription attrs[]={{0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,x)},{1,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,r)},{2,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,nx)},{3,0,VK_FORMAT_R8G8B8A8_UNORM,offsetof(Vertex,lr)}};
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};vi.vertexBindingDescriptionCount=1;vi.pVertexBindingDescriptions=&binding;vi.vertexAttributeDescriptionCount=4;vi.pVertexAttributeDescriptions=attrs;
            VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkViewport viewport{0,0,float(width),float(height),0,1};VkRect2D scissor{{0,0},{width,height}};
            VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};vp.viewportCount=1;vp.pViewports=&viewport;vp.scissorCount=1;vp.pScissors=&scissor;
            VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};raster.polygonMode=VK_POLYGON_MODE_FILL;raster.cullMode=VK_CULL_MODE_NONE;raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;raster.lineWidth=1;
            VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
            VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};ds.depthTestEnable=VK_TRUE;ds.depthWriteEnable=VK_TRUE;ds.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;
            VkPipelineColorBlendAttachmentState ca{};ca.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
            VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};cb.attachmentCount=1;cb.pAttachments=&ca;
            VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};pi.stageCount=2;pi.pStages=stages;pi.pVertexInputState=&vi;pi.pInputAssemblyState=&ia;pi.pViewportState=&vp;pi.pRasterizationState=&raster;pi.pMultisampleState=&ms;pi.pDepthStencilState=&ds;pi.pColorBlendState=&cb;pi.layout=layout_;pi.renderPass=pass_;pi.subpass=0;
            require(vkCreateGraphicsPipelines_(device_,VK_NULL_HANDLE,1,&pi,nullptr,&pipeline_),"create graphics pipeline");
            raster.cullMode=VK_CULL_MODE_BACK_BIT;
            require(vkCreateGraphicsPipelines_(device_,VK_NULL_HANDLE,1,&pi,nullptr,&terrain_pipeline_),"create terrain pipeline");
        } catch(...) { if(vert) vkDestroyShaderModule_(device_,vert,nullptr);if(frag) vkDestroyShaderModule_(device_,frag,nullptr);throw; }
        vkDestroyShaderModule_(device_,vert,nullptr);vkDestroyShaderModule_(device_,frag,nullptr);
    }
public:
    explicit VulkanScene(std::size_t budget=128u*1024u*1024u,int frame_width=960,bool asynchronous=false,bool async_mesh=false)
        :asynchronous_(asynchronous),width(static_cast<std::uint32_t>(frame_width)),height(static_cast<std::uint32_t>(frame_width*9/16)),max_mesh_bytes_(budget),arena_(budget/sizeof(Vertex)),worker_(async_mesh?std::make_unique<TerrainMeshWorker<Vertex>>(encode_mesh):nullptr),entity_worker_(async_mesh?std::make_unique<EntityMeshWorker<Vertex>>(encode_entity):nullptr) {}
    bool init() {
        try {
#ifdef _WIN32
            loader_=SDL_LoadObject("vulkan-1.dll");
#elif defined(__APPLE__)
            loader_=SDL_LoadObject("libvulkan.1.dylib");
#else
            loader_=SDL_LoadObject("libvulkan.so.1");
#endif
            if(!loader_) throw std::runtime_error("Vulkan loader unavailable");
            get_=reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_LoadFunction(loader_,"vkGetInstanceProcAddr"));
            if(!get_) throw std::runtime_error("Vulkan loader missing entry point");
#define VK_LOAD_GLOBAL(name) name##_ = reinterpret_cast<PFN_##name>(get_(VK_NULL_HANDLE,#name)); if(!name##_) throw std::runtime_error("Missing " #name);
            VK_GLOBAL(VK_LOAD_GLOBAL)
#undef VK_LOAD_GLOBAL
            VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.pApplicationName="VoxGie";app.apiVersion=VK_API_VERSION_1_0;
            VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ci.pApplicationInfo=&app;
            require(vkCreateInstance_(&ci,nullptr,&instance_),"create instance");
#define VK_LOAD_INSTANCE(name) name##_ = reinterpret_cast<PFN_##name>(get_(instance_,#name)); if(!name##_) throw std::runtime_error("Missing " #name);
            VK_INSTANCE(VK_LOAD_INSTANCE)
#undef VK_LOAD_INSTANCE
            uint32_t count=0;require(vkEnumeratePhysicalDevices_(instance_,&count,nullptr),"enumerate devices");if(!count) throw std::runtime_error("No Vulkan device");
            std::vector<VkPhysicalDevice> devices(count);require(vkEnumeratePhysicalDevices_(instance_,&count,devices.data()),"enumerate devices");
            int best=-1;uint32_t family=0;
            for(auto candidate:devices) {
                VkPhysicalDeviceProperties props{};vkGetPhysicalDeviceProperties_(candidate,&props);
                uint32_t n=0;vkGetPhysicalDeviceQueueFamilyProperties_(candidate,&n,nullptr);std::vector<VkQueueFamilyProperties> q(n);vkGetPhysicalDeviceQueueFamilyProperties_(candidate,&n,q.data());
                for(uint32_t i=0;i<n;++i) if(q[i].queueCount && (q[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)) {
                    int score=props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU?3:props.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU?2:1;
                    if(score>best) {best=score;physical_=candidate;family=i;} break;
                }
            }
            if(!physical_) throw std::runtime_error("No graphics-capable Vulkan device");
            vkGetPhysicalDeviceProperties_(physical_,&device_properties_);
            vkGetPhysicalDeviceMemoryProperties_(physical_,&memory_properties_);
            float priority=1;VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qi.queueFamilyIndex=family;qi.queueCount=1;qi.pQueuePriorities=&priority;
            VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};di.queueCreateInfoCount=1;di.pQueueCreateInfos=&qi;
            require(vkCreateDevice_(physical_,&di,nullptr,&device_),"create device");
#define VK_LOAD_DEVICE(name) name##_ = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr_(device_,#name)); if(!name##_) throw std::runtime_error("Missing " #name);
            VK_DEVICE(VK_LOAD_DEVICE)
#undef VK_LOAD_DEVICE
            vkGetDeviceQueue_(device_,family,0,&queue_);
            VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pc.queueFamilyIndex=family;pc.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            require(vkCreateCommandPool_(device_,&pc,nullptr,&pool_),"create command pool");
            VkCommandBufferAllocateInfo ac{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ac.commandPool=pool_;ac.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ac.commandBufferCount=1;
            require(vkAllocateCommandBuffers_(device_,&ac,&command_),"allocate command buffer");
            VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};fc.flags=VK_FENCE_CREATE_SIGNALED_BIT;
            require(vkCreateFence_(device_,&fc,nullptr,&fence_),"create fence");
            for(int i=0;i<(asynchronous_?2:1);++i) {
                buffer(width*height*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,readback_[i],readback_memory_[i]);
                require(vkMapMemory_(device_,readback_memory_[i],0,VK_WHOLE_SIZE,0,&readback_data_[i]),"map readback");
            }
            create_pipeline(); return true;
        } catch(const std::exception& e) { error_=e.what();return false; }
    }
    const std::string& error() const { return error_; }
    const VkPhysicalDeviceProperties& device_properties() const {return device_properties_;}
    std::size_t mesh_count() const { return meshes_.size(); }
    bool has_chunk_geometry(Vec3 c) const {auto it=meshes_.find(c);return it!=meshes_.end() && !it->second.vertices.empty();}
    std::uint64_t signature_checks() const {return signature_checks_;}
    bool budget_hit() const { return rejected_meshes_>0 || rejected_entities_>0; }
    std::uint64_t mesh_builds() const {return mesh_builds_;}
    std::size_t mesh_bytes() const {return mesh_bytes_;}
    bool entity_budget_hit() const {return rejected_entities_>0;}
    std::uint64_t geometry_uploads() const { return geometry_uploads_; }
    std::uint64_t geometry_upload_bytes() const {return geometry_upload_bytes_;}
    std::uint64_t upload_bytes() const { return upload_bytes_; }
    ~VulkanScene() {
        worker_.reset();entity_worker_.reset();
        if(device_ && vkDeviceWaitIdle_) vkDeviceWaitIdle_(device_);
        if(device_) {
            for(int i=0;i<2;++i)if(readback_data_[i] && vkUnmapMemory_)vkUnmapMemory_(device_,readback_memory_[i]);
            if(vertex_data_ && vkUnmapMemory_) vkUnmapMemory_(device_,vertex_memory_);
            if(terrain_pipeline_ && vkDestroyPipeline_) vkDestroyPipeline_(device_,terrain_pipeline_,nullptr);
            if(pipeline_ && vkDestroyPipeline_) vkDestroyPipeline_(device_,pipeline_,nullptr);
            if(layout_ && vkDestroyPipelineLayout_) vkDestroyPipelineLayout_(device_,layout_,nullptr);
            if(material_pool_ && vkDestroyDescriptorPool_) vkDestroyDescriptorPool_(device_,material_pool_,nullptr);
            if(material_layout_ && vkDestroyDescriptorSetLayout_) vkDestroyDescriptorSetLayout_(device_,material_layout_,nullptr);
            if(material_buffer_ && vkDestroyBuffer_) vkDestroyBuffer_(device_,material_buffer_,nullptr);
            if(material_memory_ && vkFreeMemory_) vkFreeMemory_(device_,material_memory_,nullptr);
            if(framebuffer_ && vkDestroyFramebuffer_) vkDestroyFramebuffer_(device_,framebuffer_,nullptr);
            if(pass_ && vkDestroyRenderPass_) vkDestroyRenderPass_(device_,pass_,nullptr);
            if(color_view_ && vkDestroyImageView_) vkDestroyImageView_(device_,color_view_,nullptr);
            if(depth_view_ && vkDestroyImageView_) vkDestroyImageView_(device_,depth_view_,nullptr);
            if(color_ && vkDestroyImage_) vkDestroyImage_(device_,color_,nullptr);
            if(depth_ && vkDestroyImage_) vkDestroyImage_(device_,depth_,nullptr);
            for(int i=0;i<2;++i)if(readback_[i] && vkDestroyBuffer_)vkDestroyBuffer_(device_,readback_[i],nullptr);
            if(vertices_ && vkDestroyBuffer_) vkDestroyBuffer_(device_,vertices_,nullptr);
            if(color_memory_ && vkFreeMemory_) vkFreeMemory_(device_,color_memory_,nullptr);
            if(depth_memory_ && vkFreeMemory_) vkFreeMemory_(device_,depth_memory_,nullptr);
            for(int i=0;i<2;++i)if(readback_memory_[i] && vkFreeMemory_)vkFreeMemory_(device_,readback_memory_[i],nullptr);
            if(vertex_memory_ && vkFreeMemory_) vkFreeMemory_(device_,vertex_memory_,nullptr);
            if(fence_ && vkDestroyFence_) vkDestroyFence_(device_,fence_,nullptr);
            if(pool_ && vkDestroyCommandPool_) vkDestroyCommandPool_(device_,pool_,nullptr);
            if(vkDestroyDevice_) vkDestroyDevice_(device_,nullptr);
        }
        if(instance_ && vkDestroyInstance_) vkDestroyInstance_(instance_,nullptr);
        if(loader_) SDL_UnloadObject(loader_);
    }
    template<class P> requires std::same_as<P, Point>
    const void* render(const std::shared_ptr<const Cache>& snapshot,const EntitySnapshot& entities,const std::vector<P>& player_points,Vector eye,double yaw,double pitch,double maxdist,Hit selected,int brush,const std::shared_ptr<const ChunkOrderView>& order) {
        std::vector<AvatarPose> poses;poses.reserve(player_points.size());
        for(const auto& pt:player_points)poses.push_back(AvatarPose::from_point(pt));
        return render(snapshot,entities,poses,eye,yaw,pitch,maxdist,selected,brush,order);
    }
    const void* render(const std::shared_ptr<const Cache>& snapshot,const EntitySnapshot& entities,const std::vector<AvatarPose>& players,Vector eye,double yaw,double pitch,double maxdist,Hit selected,int brush,const std::shared_ptr<const ChunkOrderView>& order) {
        try {
            const Cache& cache=*snapshot;
            priority_eye_=eye;farthest_valid_=false;Vec3 eye_chunk{std::int64_t(std::floor(eye.x/16)),std::int64_t(std::floor(eye.y/16)),std::int64_t(std::floor(eye.z/16))};
            if(!(eye_chunk==priority_chunk_)) {priority_chunk_=eye_chunk;++priority_generation_;}
            if(previous_cache_!=snapshot) {++cache_epoch_;if(worker_)worker_->discard_stale(cache);}
            if(order_!=order) {order_=order;cursor_=0;}
            static const ChunkOrderView none; const auto& ordered=order_?*order_:none;
            auto start=Clock::now();int built=0;
            if(worker_) {
                TerrainMeshWorker<Vertex>::Result result;
                while(Clock::now()-start<std::chrono::milliseconds(4) && worker_->pop(result)) {
                    if(result.error)std::rethrow_exception(result.error);
                    auto chunk=cache.get(result.coord);
                    if(chunk && !chunk->empty && signature(cache,result.coord)==result.signature)install_mesh(result.coord,result.signature,std::move(result.vertices));
                }
            }
            auto request=[&](Vec3 c) {
                if(!worker_)return update_one(cache,c);
                auto sig=signature(cache,c);if(worker_->submit(c,sig,snapshot)) {++mesh_builds_;return true;}return false;
            };
            auto consider=[&](Vec3 pos) {
                auto current=cache.get(pos);auto it=meshes_.find(pos);
                if(!current || current->empty) {if(it!=meshes_.end())erase(it);return;}
                if(it==meshes_.end()) {built+=request(pos);return;}
                if(it->second.rejected && (it->second.memory_generation!=memory_generation_ || it->second.priority_generation!=priority_generation_)) {
                    if(it->second.signature!=signature(cache,pos) || may_fit(pos,it->second.required_bytes))built+=request(pos);
                    else {it->second.memory_generation=memory_generation_;it->second.priority_generation=priority_generation_;it->second.checked_epoch=cache_epoch_;}
                    return;
                }
                if(it->second.checked_epoch==cache_epoch_)return;
                if(it->second.signature!=signature(cache,pos))built+=request(pos);
                else it->second.checked_epoch=cache_epoch_;
            };
            for(std::size_t i=0;i<std::min<std::size_t>(343,ordered.size()) && built<8 && (!worker_ || !worker_->full());++i) {
                // A single mesh can exceed the budget, but do not start another
                // expensive build in the same frame after that happens.
                if(built && Clock::now()-start>=std::chrono::milliseconds(4))break;
                consider(ordered[i]);
            }
            std::size_t scanned=0;
            while(!ordered.empty() && scanned<4096 && built<8 && (!worker_ || !worker_->full()) && Clock::now()-start<std::chrono::milliseconds(4)) {
                if(cursor_>=ordered.size())cursor_=0;
                consider(ordered[cursor_++]);++scanned;
            }
            if(previous_cache_!=snapshot) {
                if(!previous_cache_ || !cache.retains_mesh_chunks(*previous_cache_)) {
                    for(auto it=meshes_.begin();it!=meshes_.end();) {auto chunk=cache.get(it->first);if(!chunk || chunk->empty) {auto old=it++;erase(old);} else ++it;}
                }
                previous_cache_=snapshot;
            }
            Vector f=look(yaw,pitch),right{std::cos(yaw),0,-std::sin(yaw)};
            Vector up{-std::sin(yaw)*std::sin(pitch),std::cos(pitch),-std::cos(yaw)*std::sin(pitch)};
            auto dot=[](Vector a,Vector b){return a.x*b.x+a.y*b.y+a.z*b.z;};
            const double aspect=double(width)/height;
            const double x_origin=std::floor(eye.x/16.0)*16.0, y_origin=std::floor(eye.y/16.0)*16.0, z_origin=std::floor(eye.z/16.0)*16.0;
            std::vector<Vec3> visible;
            const ChunkFrustum frustum(maxdist,aspect);
            for(auto& [c,m]:meshes_) {
                if(m.vertices.empty()) continue;
                Vector offset{c.x*16.0+8-eye.x,c.y*16.0+8-eye.y,c.z*16.0+8-eye.z};
                double z=dot(offset,f),x=dot(offset,right),y=dot(offset,up);
                if(!frustum.visible(x,y,z))continue;
                visible.push_back(c);
            }
            Vec3 origin{static_cast<std::int64_t>(x_origin),static_cast<std::int64_t>(y_origin),static_cast<std::int64_t>(z_origin)};
            bool origin_changed=!(origin==cached_origin_);
            // Chunk-local terrain ranges stay fixed across camera motion and
            // edits to other chunks. Only changed ranges need GPU uploads.
            std::unordered_map<std::uint64_t,std::uint64_t> entity_revisions;
            entity_revisions.reserve(entities.size());for(const auto& e:entities)entity_revisions[e->id()]=e->revision();
            for(auto it=entity_meshes_.begin();it!=entity_meshes_.end();) {
                auto found=entity_revisions.find(it->first);
                if(found==entity_revisions.end() || (!entity_worker_ && found->second!=it->second.revision)) {auto bytes=it->second.vertices.size()*sizeof(Vertex);mesh_bytes_-=bytes;if(bytes)++memory_generation_;if(it->second.rejected)--rejected_entities_;it=entity_meshes_.erase(it);}else ++it;
            }
            if(entity_worker_) {
                entity_worker_->discard_stale(entity_revisions);
                auto entity_start=Clock::now();EntityMeshWorker<Vertex>::Result result;
                while(Clock::now()-entity_start<std::chrono::milliseconds(4) && entity_worker_->pop(result)) {
                    if(result.error)std::rethrow_exception(result.error);
                    auto found=entity_revisions.find(result.id);
                    if(found!=entity_revisions.end() && found->second==result.revision)install_entity(result.id,result.revision,result.anchor,std::move(result.vertices));
                }
            }
            int submitted_entities=0;
            bool sync_built_entity=false;
            std::vector<EntityPoseKey> poses;poses.reserve(entities.size());
            for(const auto& e:entities) {
                auto it=entity_meshes_.find(e->id());
                if(it!=entity_meshes_.end() && it->second.rejected && it->second.memory_generation!=memory_generation_ && !sync_built_entity) {
                    --rejected_entities_;entity_meshes_.erase(it);it=entity_meshes_.end();
                }
                const bool needs_build=(it==entity_meshes_.end() || it->second.revision!=e->revision());
                if(needs_build) {
                    if(entity_worker_) {
                        if(submitted_entities<8 && entity_worker_->submit(e))++submitted_entities;
                    } else if(!sync_built_entity) {
                        sync_built_entity=true;
                        auto mesh=mesh_entity_merged(*e);
                        install_entity(e->id(),e->revision(),mesh.anchor,encode_entity(mesh));
                        it=entity_meshes_.find(e->id());
                    }
                }
                auto pivot=e->rotation_pivot();
                const auto& p6=e->pose6d();
                poses.push_back({e->id(),it==entity_meshes_.end()?0:it->second.revision,e->origin(),pivot?pivot->pivot:Vec3{},e->offset_y(),e->rotation_angle(),pivot?pivot->axis:0,pivot?pivot->sign:0,it==entity_meshes_.end()?0:it->second.vertices.size(),bool(pivot),bool(p6),p6?p6->com_pos:Vec3d{},p6?p6->local_com:Vec3d{},p6?p6->orient:Quatd{}});
            }
            bool entity_geometry_changed=!entity_frame_valid_ || origin_changed || poses!=cached_entity_poses_;
            if(entity_geometry_changed) {
                entity_frame_.clear();
                for(const auto& e:entities) {
                    auto it=entity_meshes_.find(e->id());if(it==entity_meshes_.end())continue;
                    const auto& m=it->second;auto o=e->origin();auto first=entity_frame_.size();
                    entity_frame_.insert(entity_frame_.end(),m.vertices.begin(),m.vertices.end());
                    if(const auto& p6=e->pose6d()) {
                        const Mat3d rot=p6->orient.to_mat3();
                        const double off_lx=double(m.anchor.x)-p6->local_com.x;
                        const double off_ly=double(m.anchor.y)-p6->local_com.y;
                        const double off_lz=double(m.anchor.z)-p6->local_com.z;
                        const double base_wx=p6->com_pos.x-x_origin;
                        const double base_wy=p6->com_pos.y-y_origin;
                        const double base_wz=p6->com_pos.z-z_origin;
                        for(std::size_t i=first;i<entity_frame_.size();++i) {
                            auto& v=entity_frame_[i];
                            const Vec3d wp=rot.mul({off_lx+double(v.x),off_ly+double(v.y),off_lz+double(v.z)});
                            const Vec3d wn=rot.mul({double(v.nx),double(v.ny),double(v.nz)});
                            v.x=float(base_wx+wp.x);v.y=float(base_wy+wp.y);v.z=float(base_wz+wp.z);
                            v.nx=float(wn.x);v.ny=float(wn.y);v.nz=float(wn.z);
                        }
                    } else if(e->rotation_pivot()) {
                        for(std::size_t i=first;i<entity_frame_.size();++i) {
                            auto& v=entity_frame_[i];
                            auto point=e->world_point({double(m.anchor.x)+v.x,double(m.anchor.y)+v.y,double(m.anchor.z)+v.z});
                            auto normal=e->world_direction({v.nx,v.ny,v.nz});
                            v.x=float(point.x-x_origin);v.y=float(point.y-y_origin);v.z=float(point.z-z_origin);
                            v.nx=float(normal.x);v.ny=float(normal.y);v.nz=float(normal.z);
                        }
                    } else {
                        float dx=float(double(o.x+m.anchor.x)-x_origin),dy=float(double(o.y+m.anchor.y)-y_origin+e->offset_y()),dz=float(double(o.z+m.anchor.z)-z_origin);
                        for(std::size_t i=first;i<entity_frame_.size();++i) {
                            auto& v=entity_frame_[i];
                            v.x+=dx;v.y+=dy;v.z+=dz;
                        }
                    }
                }
                cached_entity_poses_=std::move(poses);entity_frame_valid_=true;
            }
            const auto avatar_model=active_player_voxel_model();
            bool players_changed=origin_changed || players.size()!=cached_players_.size() ||
                                 avatar_model->skin_revision!=cached_skin_revision_;
            if(!players_changed && players!=cached_players_) players_changed=true;
            if(players_changed) {
                avatar_cache_.clear();
                avatar_cache_.reserve(players.size()*avatar_model->quads.size()*6u);
                for(const auto& pl:players) {
                    for(const auto& src_q:avatar_model->quads) {
                        const auto q=PlayerVoxelModel::transform_quad(src_q,pl,x_origin,y_origin,z_origin);
                        for(int vi:{0,1,2,0,2,3}) {
                            avatar_cache_.push_back({q.p[vi][0],q.p[vi][1],q.p[vi][2],q.r,q.g,q.b,0,0,0});
                        }
                    }
                }
                cached_players_=players;
                cached_skin_revision_=avatar_model->skin_revision;
            }
            // The sun is a distant, depth-tested billboard, behind the world.
            sun_frame_.clear();
            {float y=float(eye.y-y_origin+maxdist-1),x=float(eye.x-x_origin),z=float(eye.z-z_origin),r=float((maxdist-1)*.045);
             const float p[4][3]={{x-r,y,z-r},{x+r,y,z-r},{x+r,y,z+r},{x-r,y,z+r}};
             for(int i:{0,1,2,0,2,3})sun_frame_.push_back({p[i][0],p[i][1],p[i][2],1,.945f,.698f,0,0,0});}
            cached_origin_=origin;
            require(vkWaitForFences_(device_,1,&fence_,VK_TRUE,UINT64_MAX),"wait for frame");
            const std::size_t geometry_size=arena_.extent()*sizeof(Vertex), entity_mesh_size=entity_frame_.size()*sizeof(Vertex), sun_size=sun_frame_.size()*sizeof(Vertex), entity_size=entity_mesh_size+sun_size, avatar_size=avatar_cache_.size()*sizeof(Vertex);
            VkDeviceSize size=geometry_size+entity_size+avatar_size; bool reallocated=false;
            if(size>vertex_capacity_) {
                if(vertex_data_) {vkUnmapMemory_(device_,vertex_memory_);vertex_data_=nullptr;}
                if(vertices_) {vkDestroyBuffer_(device_,vertices_,nullptr);vertices_=VK_NULL_HANDLE;}
                if(vertex_memory_) {vkFreeMemory_(device_,vertex_memory_,nullptr);vertex_memory_=VK_NULL_HANDLE;}
                vertex_capacity_=4096;while(vertex_capacity_<size) vertex_capacity_*=2;
                buffer(vertex_capacity_,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,vertices_,vertex_memory_);
                require(vkMapMemory_(device_,vertex_memory_,0,vertex_capacity_,0,&vertex_data_),"map vertices");
                reallocated=true;
            }
            std::size_t copied=0;
            auto upload_mesh=[&](Mesh& mesh) {
                if(mesh.vertices.empty())return;
                auto bytes=mesh.vertices.size()*sizeof(Vertex);
                std::memcpy(static_cast<char*>(vertex_data_)+std::size_t(mesh.first_vertex)*sizeof(Vertex),mesh.vertices.data(),bytes);
                mesh.dirty=false;copied+=bytes;
            };
            if(reallocated) {
                for(auto& [coord,mesh]:meshes_) {(void)coord;upload_mesh(mesh);}
            } else {
                for(auto coord:dirty_meshes_) {auto it=meshes_.find(coord);if(it!=meshes_.end() && it->second.dirty)upload_mesh(it->second);}
            }
            dirty_meshes_.clear();
            if(copied) {++geometry_uploads_;geometry_upload_bytes_+=copied;upload_bytes_+=copied;}
            if(entity_mesh_size && (reallocated || entity_geometry_changed || uploaded_dynamic_offset_!=geometry_size)) {
                std::memcpy(static_cast<char*>(vertex_data_)+geometry_size,entity_frame_.data(),entity_mesh_size);upload_bytes_+=entity_mesh_size;
            }
            if(sun_size) {std::memcpy(static_cast<char*>(vertex_data_)+geometry_size+entity_mesh_size,sun_frame_.data(),sun_size);upload_bytes_+=sun_size;}
            uploaded_dynamic_offset_=geometry_size;
            // Only a new pose, rebasing or a shifted range requires uploading
            // avatars again; the sun still changes every frame.
            const auto avatar_offset=geometry_size+entity_size;
            if(avatar_size && (reallocated || players_changed || uploaded_avatar_offset_!=avatar_offset)) {
                std::memcpy(static_cast<char*>(vertex_data_)+avatar_offset,avatar_cache_.data(),avatar_size);upload_bytes_+=avatar_size;
            }
            uploaded_avatar_offset_=avatar_offset;
            struct Push { float matrix[16],eye_distance[4];int32_t selection[4],origin[4];float chunk_offset[4]; } push{};
            static_assert(sizeof(Push)==128 && offsetof(Push,chunk_offset)==112);
            push.origin[0]=static_cast<int32_t>(static_cast<std::uint64_t>(origin.x)&63u);
            push.origin[1]=static_cast<int32_t>(static_cast<std::uint64_t>(origin.y)&63u);
            push.origin[2]=static_cast<int32_t>(static_cast<std::uint64_t>(origin.z)&63u);
            double near_plane=.2,far_plane=std::max(maxdist+32,256.0),k=far_plane/(far_plane-near_plane),sx=1/(aspect*.65),sy=1/.65;
            Vector rebased_eye{eye.x-x_origin,eye.y-y_origin,eye.z-z_origin};
            double m[]={sx*right.x,-sy*up.x,k*f.x,f.x,sx*right.y,-sy*up.y,k*f.y,f.y,sx*right.z,-sy*up.z,k*f.z,f.z,-sx*dot(right,rebased_eye),sy*dot(up,rebased_eye),-k*dot(f,rebased_eye)-near_plane*k,-dot(f,rebased_eye)};
            for(int i=0;i<16;++i) push.matrix[i]=float(m[i]);
            push.eye_distance[0]=float(rebased_eye.x);push.eye_distance[1]=float(rebased_eye.y);push.eye_distance[2]=float(rebased_eye.z);push.eye_distance[3]=float(maxdist);
            push.selection[0]=static_cast<int32_t>(selected.voxel ? selected.cell.x-origin.x : 0);push.selection[1]=static_cast<int32_t>(selected.voxel ? selected.cell.y-origin.y : 0);push.selection[2]=static_cast<int32_t>(selected.voxel ? selected.cell.z-origin.z : 0);push.selection[3]=selected.voxel && !(selected.entity && (selected.entity->rotation_pivot() || selected.entity->pose6d()))?brush:-1;
            require(vkResetCommandBuffer_(command_,0),"reset command buffer");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            require(vkBeginCommandBuffer_(command_,&begin),"begin command buffer");
            VkClearValue clear[2]{};clear[0].color.float32[0]=.59f;clear[0].color.float32[1]=.72f;clear[0].color.float32[2]=.80f;clear[0].color.float32[3]=1;clear[1].depthStencil={1,0};
            VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};rp.renderPass=pass_;rp.framebuffer=framebuffer_;rp.renderArea={{0,0},{width,height}};rp.clearValueCount=2;rp.pClearValues=clear;
            vkCmdBeginRenderPass_(command_,&rp,VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline_(command_,VK_PIPELINE_BIND_POINT_GRAPHICS,terrain_pipeline_);
            vkCmdBindDescriptorSets_(command_,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,0,1,&material_set_,0,nullptr);
            vkCmdPushConstants_(command_,layout_,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(push),&push);
            if(size) {
                VkDeviceSize offset=0;vkCmdBindVertexBuffers_(command_,0,1,&vertices_,&offset);
                for(auto c:visible) {
                    const auto& mesh=meshes_.at(c);
                    push.chunk_offset[0]=float(double(c.x*16)-x_origin);
                    push.chunk_offset[1]=float(double(c.y*16)-y_origin);
                    push.chunk_offset[2]=float(double(c.z*16)-z_origin);
                    // Camera, fog and selection were set once above. A chunk
                    // changes only its local-to-world offset, not all 128 bytes.
                    vkCmdPushConstants_(command_,layout_,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,offsetof(Push,chunk_offset),sizeof(push.chunk_offset),push.chunk_offset);
                    vkCmdDraw_(command_,static_cast<uint32_t>(mesh.vertices.size()),1,mesh.first_vertex,0);
                }
                // Dynamic objects and avatars retain the two-sided pipeline.
                vkCmdBindPipeline_(command_,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_);
                push.chunk_offset[0]=push.chunk_offset[1]=push.chunk_offset[2]=0;
                vkCmdPushConstants_(command_,layout_,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,offsetof(Push,chunk_offset),sizeof(push.chunk_offset),push.chunk_offset);
                const auto dynamic_count=entity_frame_.size()+sun_frame_.size()+avatar_cache_.size();
                if(dynamic_count)vkCmdDraw_(command_,static_cast<uint32_t>(dynamic_count),1,static_cast<uint32_t>(arena_.extent()),0);
            }
            vkCmdEndRenderPass_(command_);
            VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={width,height,1};
            const int write_slot=asynchronous_?next_readback_:0;
            vkCmdCopyImageToBuffer_(command_,color_,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback_[write_slot],1,&copy);
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier_(command_,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
            require(vkEndCommandBuffer_(command_),"end command buffer");
            require(vkResetFences_(device_,1,&fence_),"reset fence");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&command_;
            require(vkQueueSubmit_(queue_,1,&submit,fence_),"submit frame");
            if(!asynchronous_) {
                require(vkWaitForFences_(device_,1,&fence_,VK_TRUE,UINT64_MAX),"read frame");
                return readback_data_[write_slot];
            }
            // The fence waited above protects the previous mapped buffer. The
            // GPU now writes the other buffer while SDL consumes that frame.
            int completed=submitted_readback_;submitted_readback_=write_slot;next_readback_=1-write_slot;
            if(completed<0) {
                require(vkWaitForFences_(device_,1,&fence_,VK_TRUE,UINT64_MAX),"read first frame");
                completed=write_slot;
            }
            return readback_data_[completed];
        } catch(const std::exception& e) {error_=e.what();return nullptr;}
    }
    int frame_width() const {return static_cast<int>(width);}
    int frame_height() const {return static_cast<int>(height);}
#undef VK_GLOBAL
#undef VK_INSTANCE
#undef VK_DEVICE
};
