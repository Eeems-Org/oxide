TEMPLATE = subdirs

SUBDIRS =  \
    libblight \
    liboxide \
    libblight_protocol \
    blight \
    test_app

INSTALLS += $$SUBDIRS
