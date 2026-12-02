// Regenerate the checked-in Vulkan SPIR-V arrays with @webgpu/glslang 0.0.15.
// Example: npm install --prefix build/shader-tools @webgpu/glslang@0.0.15
//          NODE_PATH=build/shader-tools/node_modules node tools/compile-shaders.cjs
const fs = require('fs');
const path = require('path');
const glslang = require('@webgpu/glslang')();
const root = path.resolve(__dirname, '..');
for (const [extension, stage] of [['vert','vertex'],['frag','fragment']]) {
  const source = fs.readFileSync(path.join(root,'shaders','scene.'+extension),'utf8');
  const words = glslang.compileGLSL(source,stage);
  const content = Array.from(words, w => '0x'+w.toString(16).padStart(8,'0')+'u').join(',\n')+'\n';
  fs.writeFileSync(path.join(root,'src','vulkan_'+extension+'_spv.inc'),content);
}
