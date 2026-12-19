from pathlib import Path

root = Path(__file__).resolve().parents[1]
main = (root / "native/src/main_ps4.c").read_text()
version_header = (root / "native/src/app_version.h").read_text()

# A published release older than the installed development build is normal.
# Only malformed/uncomparable version strings should produce VERSION CHECK ERROR.
assert 'else if(cmp==-1)' in main
assert 'snprintf(g_update_value,sizeof(g_update_value),"NEWER BUILD")' in main
assert 'cmp==-2 means one of the version strings was malformed' in main
assert 'snprintf(g_update_value,sizeof(g_update_value),"VERSION CHECK ERROR")' in main
assert 'SMARTTUBE_APP_VERSION' in version_header
assert 'NEWER BUILD' in main and 'UP TO DATE' in main and 'UPDATE v%s' in main
