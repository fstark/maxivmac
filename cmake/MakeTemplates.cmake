# Puts together the templates of a development build: the folders of
# dist/templates, with links to the disks they share.  The installed ones have copies.
#
# cmake -DSOURCE=<repository> -DDEST=<folder> "-DDISKS=<disk>;..." -P MakeTemplates.cmake
file(REMOVE_RECURSE "${DEST}")
file(COPY "${SOURCE}/dist/templates/" DESTINATION "${DEST}")
file(MAKE_DIRECTORY "${DEST}/disks")
foreach(DISK IN LISTS DISKS)
    file(CREATE_LINK "${SOURCE}/extras/disks/${DISK}" "${DEST}/disks/${DISK}"
        SYMBOLIC COPY_ON_ERROR)
endforeach()
