# Puts the number from the VERSION file into the firmware
Import("env")
v = open("VERSION").read().strip()
env.Append(CPPDEFINES=[("FW_VERSION", env.StringifyMacro(v))])
