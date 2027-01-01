  10 MODE 7
  20 PRINT "TubeNix terminal client"
  30 PRINT "Press ESC to return to BBC BASIC."
  40 PRINT
  50 REM R1 status/data are at &FEF8/&FEF9 on the BBC host.
  60 REPEAT
  70   K%=INKEY(0)
  80   S%=?( &FEF8)
  90   IF K%>=0 AND (S% AND &40)<>0 THEN ?&FEF9=K%
 100   IF (S% AND &80)<>0 THEN
 110     C%= ?&FEF9
 120     IF C%=127 THEN VDU 8,32,8 ELSE VDU C%
 130   ENDIF
 140 UNTIL INKEY(-256)
 150 END
