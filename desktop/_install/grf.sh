# Basics
ins_libepoxy(){
	at  https://download.gnome.org/sources/libepoxy/1.5/libepoxy-1.5.10.tar.xz && 
	oa
}
ins_pixman(){
	at  https://www.cairographics.org/releases/pixman-0.46.4.tar.gz && oa
}
ins_cairo(){
	at https://www.cairographics.org/releases/cairo-1.18.4.tar.xz && oa
}

ins_libpng(){
	at  https://downloads.sourceforge.net/libpng/libpng-1.6.50.tar.xz && 
	oa && make clean && r32
}

ins_freetype(){
	at https://downloads.sourceforge.net/freetype/freetype-2.14.1.tar.xz &&
	o && bd && sed -ri "s:.*(AUX_MODULES.*valid):\1:" modules.cfg &&

sed -r "s:.*(#.*SUBPIXEL_RENDERING) .*:\1:" \
    -i include/freetype/config/ftoption.h  &&

ca --prefix=/usr --enable-freetype-config --disable-static &&
	make clean &&
	cf32 --prefix=/usr --enable-freetype-config --disable-static && mo && mi32
}






# HW Accel

ins_libdrm(){
	at https://dri.freedesktop.org/libdrm/libdrm-2.4.126.tar.xz && oa -D udev=true -D valgrind=disabled && r32 -D udev=true -D valgrind=disabled
}
ins_spirv_translator(){
	project="SPIRV-LLVM-Translator"
	at https://github.com/KhronosGroup/SPIRV-LLVM-Translator/archive/v22.1.2/SPIRV-LLVM-Translator-22.1.2.tar.gz && o && bd &&
	mkdir build &&
cd    build &&

cmake -D CMAKE_INSTALL_PREFIX=/usr                   \
      -D CMAKE_BUILD_TYPE=Release                    \
      -D BUILD_SHARED_LIBS=ON                        \
      -D CMAKE_SKIP_INSTALL_RPATH=ON                 \
      -D LLVM_EXTERNAL_SPIRV_HEADERS_SOURCE_DIR=/usr \
      -G Ninja ..                                    &&
ninja && ninja install

	
}
ins_spirv_headers(){
	project="SPIRV-Headers-vulkan-sdk"
	at https://github.com/KhronosGroup/SPIRV-Headers/archive/vulkan-sdk-1.4.350.0/SPIRV-Headers-vulkan-sdk-1.4.350.0.tar.gz &&
	cmn -D CMAKE_INSTALL_PREFIX=/usr 
}

ins_spirv_tools2(){
	project="SPIRV-Tools-vulkan-sdk"
	at https://github.com/KhronosGroup/SPIRV-Tools/archive/vulkan-sdk-1.4.350.0/SPIRV-Tools-vulkan-sdk-1.4.350.0.tar.gz && o && wbd && bd &&\
 cmn -D SPIRV_WERROR=OFF \
      -D BUILD_SHARED_LIBS=ON \
      -D SPIRV_TOOLS_BUILD_STATIC=OFF \
      -D SPIRV-Headers_SOURCE_DIR=/usr 
}

ins_spirv_tools(){
	project="SPIRV-Tools-vulkan-sdk"
	at https://github.com/KhronosGroup/SPIRV-Tools/archive/vulkan-sdk-1.4.350.0/SPIRV-Tools-vulkan-sdk-1.4.350.0.tar.gz && o  && bd &&
mkdir build &&
cd    build &&

cmake -D CMAKE_INSTALL_PREFIX=/usr     \
      -D CMAKE_BUILD_TYPE=Release      \
      -D SPIRV_WERROR=OFF              \
      -D BUILD_SHARED_LIBS=ON          \
      -D SPIRV_TOOLS_BUILD_STATIC=OFF  \
      -D SPIRV-Headers_SOURCE_DIR=/usr \
      -G Ninja .. &&
ninja && ninja install
}


ins_libvdpau(){
	at https://gitlab.freedesktop.org/vdpau/libvdpau/-/archive/1.5/libvdpau-1.5.tar.bz2 && oa
}
ins_libglvnd(){
	at https://gitlab.freedesktop.org/glvnd/libglvnd/-/archive/v1.7.0/libglvnd-v1.7.0.tar.gz &&
	oa 
}
ins_glslang(){
	at https://github.com/KhronosGroup/glslang/archive/16.0.0/glslang-16.0.0.tar.gz && cmn -D CMAKE_INSTALL_PREFIX=/usr     \
      -D CMAKE_BUILD_TYPE=Release      \
      -D ALLOW_EXTERNAL_SPIRV_TOOLS=ON \
      -D BUILD_SHARED_LIBS=ON          \
      -D GLSLANG_TESTS=OFF 
}
ins_libclc(){
	 project="llvm-project"
	 at https://github.com/llvm/llvm-project/releases/download/llvmorg-22.1.0/llvm-project-22.1.0.src.tar.xz && o &&
	mkdir libclc/build &&
	cd    libclc/build &&

	cmake -D CMAKE_INSTALL_PREFIX=/usr \
		  -D CMAKE_BUILD_TYPE=Release  \
		  -G Ninja ..                  &&
	ninja &&
	ninja install
	 
}
ins_mesa(){
	export CURL_CA_BUNDLE=/etc/ssl/certs/bundle.crt
	
	at https://mesa.freedesktop.org/archive/mesa-26.0.7.tar.xz &&
	oa -D platforms=x11 \
   -D gallium-drivers=r600,softpipe,radeonsi,d3d12,iris \
   -D gallium-va=enabled \
   -D vulkan-drivers=amd,swrast,intel_hasvk \
   -D glvnd=enabled \
   -D glx=dri \
   -D video-codecs=all \
   -D egl-native-platform=x11 \
   -D egl=enabled \
   -D gbm=enabled \
   -D libunwind=disabled
}
ins_mesa32(){
	project="mesa"
	at https://mesa.freedesktop.org/archive/mesa-26.0.7.tar.xz &&
	export CURL_CA_BUNDLE=/etc/ssl/certs/bundle.crt &&\
	o && mes32 \
      -D platforms=x11 \
      -D gallium-drivers=r600,softpipe,radeonsi,d3d12,iris \
      -D vulkan-drivers=amd,swrast,intel_hasvk  \
       -D glvnd=enabled \
		-D glx=dri \
      -D video-codecs=all \
      -D egl-native-platform=x11 \
      -D egl=enabled \
       -D gbm=enabled \
      -D libunwind=disabled

}
# misc
ins_ImageMagick(){
	at https://github.com/ImageMagick/ImageMagick/archive/refs/tags/7.1.2-25.tar.gz 7.1.2-25 tar-gz &&
	oa --with-modules
}

ins_yad(){
	at https://github.com/v1cont/yad/archive/refs/tags/v14.2.tar.gz 14.2 tar.gz &&
	o && autoreconf -ivf && ca
}
