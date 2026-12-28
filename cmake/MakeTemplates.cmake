# Puts together the templates of a development build: the folders of
# dist/templates, with links to their disks.  The installed ones have copies.
#
# cmake -DSOURCE=<repository> -DDEST=<folder> "-DDISKS=<template>|<disk>;..." -P MakeTemplates.cmake
file(REMOVE_RECURSE "${DEST}")
file(COPY "${SOURCE}/dist/templates/" DESTINATION "${DEST}")
foreach(PAIR IN LISTS DISKS)
    string(REPLACE "|" ";" PAIR "${PAIR}")
    list(GET PAIR 0 TEMPLATE)
    list(GET PAIR 1 DISK)
    file(MAKE_DIRECTORY "${DEST}/${TEMPLATE}.mac/disks")
    file(CREATE_LINK "${SOURCE}/extras/disks/${DISK}"
        "${DEST}/${TEMPLATE}.mac/disks/${DISK}" SYMBOLIC COPY_ON_ERROR)
endforeach()
