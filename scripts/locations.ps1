# Read mandatory labels only. Low-integrity executables cannot write an
# ordinary user's TEMP directory, Start menu, preferences or uninstall keys.
if (!('ICM.Build.Locations' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
namespace ICM.Build {
    public static class Locations {
        [DllImport("advapi32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
        static extern uint GetNamedSecurityInfoW(string path, int type, uint info,
            IntPtr owner, IntPtr group, IntPtr dacl, out IntPtr sacl, out IntPtr sd);
        [DllImport("advapi32.dll", SetLastError=true)]
        static extern bool GetAce(IntPtr acl, uint index, out IntPtr ace);
        [DllImport("kernel32.dll")]
        static extern IntPtr LocalFree(IntPtr p);
        [DllImport("shell32.dll")]
        static extern int SHGetKnownFolderPath(ref Guid id, uint flags, IntPtr token, out IntPtr path);

        public static bool Low(string path) {
            IntPtr sacl, sd;
            // SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION
            uint err=GetNamedSecurityInfoW(path,1,0x10,IntPtr.Zero,IntPtr.Zero,IntPtr.Zero,out sacl,out sd);
            if (err!=0) throw new Win32Exception((int)err);
            try {
                if (sacl==IntPtr.Zero) return false;
                int count=(ushort)Marshal.ReadInt16(sacl,4);
                for (uint i=0;i<count;i++) {
                    IntPtr ace;
                    if (!GetAce(sacl,i,out ace)) throw new Win32Exception(Marshal.GetLastWin32Error());
                    if (Marshal.ReadByte(ace)!=0x11) continue; // SYSTEM_MANDATORY_LABEL_ACE
                    var sid=new System.Security.Principal.SecurityIdentifier(IntPtr.Add(ace,8));
                    if (sid.Value=="S-1-16-4096" || sid.Value=="S-1-16-0") return true;
                }
                return false;
            } finally { LocalFree(sd); }
        }
        public static string Downloads() {
            var folder=new Guid("374DE290-123F-4565-9164-39C4925E467B");
            IntPtr ptr;
            Marshal.ThrowExceptionForHR(SHGetKnownFolderPath(ref folder,0,IntPtr.Zero,out ptr));
            try { return Marshal.PtrToStringUni(ptr); }
            finally { Marshal.FreeCoTaskMem(ptr); }
        }
    }
}
'@
}

function Get-ICMDistribution([string]$Project) {
    $folder=Join-Path $Project 'dist'
    $probe=if (Test-Path -LiteralPath $folder) {$folder} else {$Project}
    if ([ICM.Build.Locations]::Low($probe)) {
        return Join-Path ([ICM.Build.Locations]::Downloads()) 'ICM'
    }
    return $folder
}

function Assert-ICMReleaseLabel([string]$Path) {
    if ([ICM.Build.Locations]::Low($Path)) {
        throw "Windows marks this path Low integrity. Choose a standard user build/output location: $Path"
    }
}
