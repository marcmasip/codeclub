#!/usr/bin/env bash

. ./conf.sh
. $ldir/script/show.sh

knv="${KNV:-7.1-rc3}"
kn="linux-club-$2"
kcdir="${KCDIR:-$cdir/desktop/_kernel}"

case "${1:-}" in

conf) say "Configurar $kn en BDIR ?"
	mkdir -p "$bdir/$kn"
	cd "$bdir/$kn"
	if [[ ! -e "$bdir/$kn/.config" ]]; then
		cp "$kcdir/.config-$kn" "$bdir/$kn/.config"
	fi
	make -C "$ldir/develop/linux-$knv" O="$bdir/$kn" menuconfig
	make -C "$ldir/develop/linux-$knv" O="$bdir/$kn" prepare
;;

save) say "Guardar $kn en BDIR ?"

	if [[ -e "$bdir/$kn/.config" ]]; then
		cp "$bdir/$kn/.config" "$kcdir/.config-$kn-$knv" 
	fi

;;

make) say "Compilando $kn en BDIR"
	mkdir -p "$bdir/$kn"
	cd "$bdir/$kn"
	#cp "$ldir/conf/.config-$kn" "$bdir/$kn/.config"
	make -j6 -C "$ldir/develop/linux-$knv" O="$bdir/$kn" bzImage
;;
	
	
modules) say "Modules $kn en BDIR"
	mkdir -p "$bdir/$kn"
	cd "$bdir/$kn"
	#cp "$ldir/conf/.config-$kn" "$bdir/$kn/.config"
	make -j6 -C "$ldir/develop/linux-$knv" O="$bdir/$kn" modules &&\
	mkdir -p "$bdir/$kn" &&\
        DEST="$bdir/$kn/dist" &&\
        mkdir -p "$DEST" &&\
	make -C "$ldir/develop/linux-$knv" O="$bdir/$kn" \
             INSTALL_MOD_PATH="$DEST" modules_install
;;
esac
